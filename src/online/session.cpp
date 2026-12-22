// The online session of the client: connection, login, the messages of the server and the own reports
// (docs/server.md, docs/protocol.md). SDL-free, so the self test drives it against a server like the program does;
// the platform layer only supplies the clock and the cockpit message window (Hooks).
#include "online/session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <tuple>

#include "game/cargo.h"
#include "game/socrates.h"
#include "net/address.h"
#include "net/auth.h"
#include "net/game_bridge.h"

namespace sarac {

OnlineSession::OnlineSession(FrontEnd& front, std::unique_ptr<World>& world, Hooks hooks)
    : front_(front), world_(world), hooks_(std::move(hooks)) {}

OnlineSession::~OnlineSession() { shutdown(); }

void OnlineSession::shutdown() {
  leave();  // also the single player's globals again (prices, missions, points: no hook into this session stays)
  netT.reset();
  if (netInit) net::shutdownNetworking();
  netInit = false;
}

int64_t OnlineSession::nowMs() const { return hooks_.now ? hooks_.now() : 0; }

bool OnlineSession::online() const { return netC && netC->state() == net::Client::State::Online; }

bool OnlineSession::readPasswordFile(const std::string& path, std::string* err) {
  std::ifstream in(path);
  if (!std::getline(in, netPassword)) {
    if (err) *err = "--password-file: cannot read " + path;
    return false;
  }
  if (!netPassword.empty() && netPassword.back() == '\r') netPassword.pop_back();
  if (!net::auth::validPassword(netPassword)) {
    if (err) *err = "--password-file: the password needs at least " + std::to_string(net::auth::kMinPasswordChars) + " characters";
    return false;
  }
  netPasswordFromFile = true;
  return true;
}

void OnlineSession::leave() {
  if (netC) netC->leave();
  netC.reset();
  remotes.clear();
  if (world_) world_->setRemoteSubs({});
  resetEconomy();  // single player table again
  resetMissions(true);
  pointsSink() = nullptr;  // single player: the own sum again
  netScoreEvents.clear();
  front_.online = false;
  front_.cityTrades.clear();
  front_.salaryRequests.clear();
}

OnlineSession::CityExit OnlineSession::leaveCity() {
  FrontEnd& front = front_;
  if (!front.leaveCityRequested || !world_) return CityExit::None;
  World& world = *world_;
  const uint64_t now = uint64_t(nowMs());
  if (online() && !cityLeave.asked && front.currentCitySel() > 0 && !world.combat()) {  // 0x3D FUN_004acc40 (Main 0x47248a)
    cityLeave = {true, true, front.currentCity, front.currentCitySel(), now, {}};
    send(net::encode(net::CitySaracsRequest{uint8_t(cityLeave.sel)}));
    ++cityRequests_;
  }
  if (cityLeave.waiting && now - cityLeave.since > kCityLeaveWaitMs) cityLeave.waiting = false;  // no answer: a random gate
  if (cityLeave.waiting) return CityExit::Waiting;
  front.leaveCityRequested = false;
  // without the server's answer (offline, combat, timeout) a random gate of all (asm 0x53228c:
  // FUN_0047b1f0(0, FUN_00422270() - 1)); online the answer already chose one (exitGateChosen)
  if (!exitGateChosen) world.chooseExitGate(front.currentCity, {});
  exitGateChosen = false;
  cityLeave = {};
  if (world.inCapsule() && !front.player.capsule) world.recoverFromCapsule();  // new SARAC bought
  world.undock(front.currentCity);
  netPlaced = true;
  // the transport ships flew on during the city stay (FUN_0041f8a0 -> FUN_00552ac0 with the city clock)
  if (cityStaySince) world.advanceTransports(int(now - cityStaySince));
  cityStaySince = 0;
  return CityExit::Undocked;
}

void OnlineSession::enteredCity(int sel) {
  cityStaySince = uint64_t(nowMs());
  cityLeave = {};
  exitGateChosen = false;
  if (online() && world_ && !world_->combat() && sel >= 1 && sel <= 6)
    send(net::encode(net::CityEntered{0, uint8_t(sel)}));
}

// I27 (own): the server's version answer says who has to update - the player (the server is newer) or the server's
// operator (it is older) - with the download page the server names, else the project's release page
std::vector<FrontEnd::NoteLine> OnlineSession::versionNote(const std::string& rejectText, int ownProtocol,
                                                           const std::string& ownProgram) {
  const auto v = net::parseVersionReject(rejectText);
  if (!v || v->protocol == ownProtocol) return {{"login.version", {}}};
  const std::string server = v->program.empty() ? "?" : v->program;
  const std::string url = v->download.empty() ? std::string(OPENSARAC_RELEASES_URL) : v->download;
  if (v->protocol > ownProtocol) return {{"login.update", {server, ownProgram}}, {"login.download", {url}}};
  return {{"login.older", {server, ownProgram}}, {"login.download", {std::string(OPENSARAC_RELEASES_URL)}}};
}

// the radio screen's link (FUN_004795e0 -> Chat_Handler FUN_004e8ad0): Strg+R at sea and, online, the agents' room
// of a city (A54)
void OnlineSession::fillRadioLink(FrontEnd::RadioLink& l) {
  std::unique_ptr<World>& world = world_;
  l.radio = &world->radioMut();
  l.combat = world->combat();
  l.jammed = world->jammed();      // DAT_00603b64: own jammer or one of the others (FUN_0041f230)
  l.ownJammer = world->jamming();  // DAT_00603b60
  l.descrambler = world->descrambler();
  l.ownCity = world->radio().ownCity();  // team in team combat
  l.square = world->mapSquare(world->subPos().x, world->subPos().z);
  l.say = [&](const std::string& t) { world->radioSay(t); };
  const bool online = netC && netC->state() == sarac::net::Client::State::Online;
  if (online) {  // private chat (FUN_004e4b00)
    l.priv = &world->privateChat();
    l.ownStation = netC->welcome().station;
    l.invite = [&](int st) { world->privateChat().open(st, nowMs(), world->jammed()); };
    l.report = [&](const sarac::PlayerReport::Out& o) {  // 0x93 / 0x94 (FUN_0041f720)
      if (netC && netC->state() == sarac::net::Client::State::Online)
        netC->send(sarac::net::encode(sarac::net::ReportPlayer{uint16_t(o.station), o.about, o.subject, o.lines}),
                   sarac::net::Delivery::Reliable);
    };
    l.find = [&](const std::string& n) {  // DAT_005c6010: 0xB3 FUN_004ae0c0
      if (netC && netC->state() == sarac::net::Client::State::Online)
        netC->send(sarac::net::encode(sarac::net::ChatFind{n}), sarac::net::Delivery::Reliable);
    };
  }
}

// Agententreff in SEL_DEP: online the radio screen with CHAT_CIT / CHAT_PIR, offline (false) the AgentMeet
bool OnlineSession::cityRadio(FrontEnd::RadioLink& l) {
  if (!world_ || !online() || world_->combat()) return false;
  fillRadioLink(l);
  return true;
}

void OnlineSession::start() {  // NET_ENT.DLG opened: (re)connect with the name and game of CODENAME
  FrontEnd& front = front_;
  using Step = FrontEnd::NetStep;
  if (netC) netC->leave();
  netC.reset();
  remotes.clear();
  netEntered = false;
  netHasLast = false;
  netCargoReady = false;
  netHitsApplied = netHitsSent = 0;
  netChatSlots = {-1, -1, -1, -1, -1, -1};
  sarac::economy().valid = false;  // FUN_004aeb00 online: no prices until the server's 0x1F
  sarac::resetMissions(false);     // online (DAT_005c6010 != 0): no start mission, the server's 0x72 fill the list
  netPricesCity = 0;
  refineryKeyWait = false;
  netScoreEvents.clear();
  netWarsKnown = false;
  cityLeave = {};
  exitGateChosen = false;
  netState = sarac::net::Client::State::Idle;
  std::string err;
  if (!netInit) {
    if (!sarac::net::initNetworking(&err)) { front.netProgress(Step::ConnectFailed, err); return; }
    netInit = true;
    netT = sarac::net::createTransport();
  }
  netC = std::make_unique<sarac::net::Client>(*netT);
  if (!deviceKeyTried && !deviceKeyFile.empty()) {  // A313
    deviceKeyTried = true;
    std::string kerr;
    deviceKey = sarac::net::auth::deviceKey(deviceKeyFile, &kerr);
    if (!deviceKey) std::fprintf(stderr, "device key: %s (logins with the password only)\n", kerr.c_str());
  }
  if (deviceKey) netC->setDeviceKey(*deviceKey);
  if (netPasswordFromFile || netPasswordName == front.playerName) netC->setPassword(netPassword);
  netC->createAccounts = netPasswordFromFile;
  if (!netC->start(front.netAddress, front.playerName, netGameCode(front.mode), &err,
                   uint8_t(std::clamp(front.arena, 1, 10)))) {
    netC.reset();
    front.netProgress(Step::ConnectFailed, err);
  }
}

void OnlineSession::frame() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  using sarac::net::Client;
  const int64_t now = nowMs();
  netC->tick(now);
  if (auto pw = front.takePassword()) {  // A303
    auto npw = front.takeNewPassword();     // A310: F3 changes it with this login
    if (netC->providePassword(*pw, npw ? *npw : std::string())) {
      netPassword = npw ? *npw : *pw;
      netPasswordName = front.playerName;
      passwordChangeAsked = npw.has_value();
    }
    sarac::net::auth::wipe(*pw);
    if (npw) sarac::net::auth::wipe(*npw);
  }
  if (netC->state() == Client::State::NeedPassword && front.state() != FrontEnd::State::NetEnter) {  // Esc
    netC->leave();
    netC.reset();
    netState = Client::State::Idle;
    return;
  }
  if (netC->state() != netState) {
    using Step = FrontEnd::NetStep;
    const auto before = netState;
    netState = netC->state();
    // NET_ENT.DLG steps: connection (1 / 2), login (3 / 4)
    if (netState == Client::State::LoggingIn) front.netProgress(Step::ConnectOk);
    if (netState == Client::State::NeedPassword) {
      front.netProgress(Step::ConnectOk);
      front.askPassword(netC->newAccount());
    }
    if (netState == Client::State::Online) {
      front.netProgress(Step::LoginOk);
      if (passwordChangeAsked) {  // A310
        if (!netC->passwordChanged() && !netPasswordFromFile) {  // the kept password is not known here: ask next time
          sarac::net::auth::wipe(netPassword);
          netPasswordName.clear();
        }
        if (hooks_.notice) hooks_.notice(netC->passwordChanged() ? "password.changed" : "password.unchanged");
      }
      passwordChangeAsked = false;
      netC->send(sarac::net::encodeCargoRequest(), sarac::net::Delivery::Reliable);  // original 0x05
    }
    if (netState == Client::State::Rejected) {
      using R = sarac::net::RejectReason;
      const R why = netC->rejection().reason;
      // a version answer that names the server's version is said in the note below (I27), not as the raw text
      const bool versionKnown = why == R::Version && sarac::net::parseVersionReject(netC->rejection().text);
      front.netProgress(Step::LoginFailed, versionKnown ? std::string() : netC->rejection().text);
      if (why == R::Version) front.setLoginNote(versionNote(netC->rejection().text));  // I27
      else
        front.setLoginNote(why == R::BadPassword       ? "login.wrong"
                           : why == R::TooManyAttempts ? "login.limit"
                           : why == R::NameInUse       ? "login.inuse"
                                                       : "");
      if (why == R::BadPassword && !netPasswordFromFile) {
        sarac::net::auth::wipe(netPassword);
        netPasswordName.clear();
      }
    }
    // F6 / A308: the connection broke while playing (VCNSERVCMD_FATALLOSTCONNECTION -> Net_StatusScreen): NET_EX.DLG
    if ((netState == Client::State::Closed || netState == Client::State::Rejected) && before == Client::State::Online &&
        netEntered) {
      ++lostCount_;
      front.netLost();
    }
    if (netState == Client::State::Closed) {
      if (before == Client::State::Connecting) {
        front.netProgress(Step::ConnectFailed, netC->closeReason());
        front.setLoginNote(netC->hostUnknown() ? "login.host" : "login.noanswer");
      }
      else if (before == Client::State::LoggingIn || before == Client::State::NeedPassword) front.netProgress(Step::LoginFailed, netC->closeReason());
    }
    static const char* kNames[] = {"idle", "connecting", "logging in", "online", "rejected", "closed", "waiting for the password"};
    std::fprintf(stderr, "net: %s", kNames[int(netState)]);
    if (netState == Client::State::Online) std::fprintf(stderr, " (station %u)", netC->welcome().station);
    if (netState == Client::State::Rejected) std::fprintf(stderr, " (%s)", netC->rejection().text.c_str());
    if (netState == Client::State::Closed) std::fprintf(stderr, " (%s)", netC->closeReason().c_str());
    std::fprintf(stderr, "\n");
  }
  if (netState == Client::State::Online && !netEntered && netC->gameInfo().gameMode != 0 && netC->startInfoDone() &&
      front.state() == FrontEnd::State::NetEnter) {  // 0x8C: Main 0x47602f waits for DAT_006427f4  // GameInfo follows the Welcome: start the game the server plays
    const uint8_t gm = netC->gameInfo().gameMode;
    netEntered = true;
    front.netOnline(gm == 1 ? GameMode::TeamCombat : gm == 2 ? GameMode::FreeForAll : GameMode::Full);
  }
  // login answer -> FUN_004a2380: Player +0x3D2 / +0x3D0 / +0x3D4 from the record (known players, Welcome v40)
  if (netState == Client::State::Online && netEntered && world && world.get() != netCountersWorld) {
    const auto& wl = netC->welcome();
    if (!wl.newPlayer) world->setOwnCounters(wl.kills, wl.downed, wl.crashes);
    netCountersWorld = world.get();
  }
  const bool atSea = world && front.seaPlaced();
  if (netState == Client::State::Online) {  // city prices: on entering a city (City_DepartmentHandler 0xD with reset)
    int sel = front.currentCitySel();            // and every 30 s while +0x3C1 is set (FUN_004426e0 -> FUN_004aeb50)
    // A245: docked at an outpost / a refinery while the table is not valid, the department waits for it
    // (FUN_00477430 / FUN_00477610 / FUN_0047a280 / FUN_004789a0 poll *DAT_00642824 each frame); **assumption**:
    // OpenSARAC asks for the prices of Player_CurrentCity (FUN_004bff40: outpost owner, at sea +0x3CE) meanwhile,
    // as FUN_004cb180 / FUN_004f4cc0 do (FUN_004aeb50(0, -1)), so the wait cannot last
    if (sel == 0 && atSea && !sarac::economy().valid) {
      if (const int o = world->dockableOutpost(); o >= 0) sel = world->outpostOwner(o);
      else if (world->dockableRefinery() >= 0 || refineryKeyWait)
        sel = front.homeCity > 0 ? front.homeCity : front.player.lastHome > 0 ? front.player.lastHome : 1;
    }
    if (sel > 0 && (sel != netPricesCity || now - netPricesAt > 30000)) {
      if (sel != netPricesCity) sarac::economy().valid = false;
      netC->send(sarac::net::encode(sarac::net::CityPricesRequest{uint8_t(sel)}), sarac::net::Delivery::Reliable);
      netPricesAt = now;
    }
    netPricesCity = sel;
  }
  // game messages of the server: damage from other players, destruction notices, team scores
  const uint16_t me = netC->welcome().station;
  for (const auto& msg : netC->takeInbox()) {
    const auto type = sarac::net::peekType(msg);
    if (type && *type == sarac::net::MsgType::CityPrices) {  // 0x1F -> FUN_004a45a0: table, refresh when changed
      if (auto p = sarac::net::decodeCityPrices(msg); p && sarac::setEconomy(p->city, p->buy, p->sell))
        front.pricesChanged();
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryState) {  // 0x4B / 0x54 -> FUN_004a62d0 / FUN_004a6ab0
      if (auto m = sarac::net::decodeRefineryState(msg); m && world) {
        std::vector<sarac::World::NetPlace> pl;
        for (const auto& p : m->places) pl.push_back({p.level, int(p.damage), (long long)p.ageS});
        world->applyRefinery(m->refinery, m->owner, m->city, m->name, pl, m->account, m->autoTransport != 0);
        world->setRefineryName(m->refinery, m->refName);  // 0x7C (FUN_004a8070 -> FUN_00517b50)
        if (m->owner == 3) front.refinerySold(m->refinery);  // 0x4E after the own 0x80
        if (front.state() == FrontEnd::State::Refinery && front.refinery.index == m->refinery) front.refreshRefinery();
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::WarFlags) {  // 0x26 -> FUN_004a4b80
      if (auto m = sarac::net::decodeWarFlags(msg); m && world) {
        world->applyWarFlags(m->war, netWarsKnown);
        netWarsKnown = true;
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryAccount) {  // 0x5B -> FUN_004a7280 / 0x5C -> FUN_004a72f0
      if (auto m = sarac::net::decodeRefineryAccount(msg)) front.refineryAccountAnswer(m->refinery, m->kind == 1, m->amount);
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryStock) {  // 0x4D / 0x48
      if (auto m = sarac::net::decodeRefineryStock(msg); m && !m->request) {
        front.stockReceived(m->refinery, {m->regulators[0], m->regulators[1], m->regulators[2], m->regulators[3]}, m->goods);
        auto orders = [](const std::vector<sarac::net::FactoryEntry>& v) {
          std::vector<sarac::RefineryOrder> o;
          for (const auto& e : v) o.push_back({e.item, e.count, e.mask});
          return o;
        };
        front.factoryReceived(m->refinery, m->autoProduction != 0, {m->points[0], m->points[1], m->points[2], m->points[3]},
                              orders(m->queue), orders(m->produced));
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefinerySellInfo) {  // 0x5E
      if (auto m = sarac::net::decodeRefinerySellInfo(msg)) {
        front.sellInfoReceived(m->refinery, m->cityOwned != 0, m->account, m->total,
                               {m->regulators[0], m->regulators[1], m->regulators[2], m->regulators[3]});
        std::vector<sarac::RefineryOrder> pieces;
        for (const auto& e : m->produced) pieces.push_back({e.item, e.count, e.mask});
        front.foreignProducedReceived(m->refinery, pieces);
      }
      continue;
    }
    // A264: animals
    if (type && *type == sarac::net::MsgType::AnimalAttack) {  // 0x12 / 0x22 / 0x14 / 0x95
      if (auto m = sarac::net::decodeAnimalAttack(msg); m && world)
        world->applyAnimalAttack(m->kind, m->animal, m->station,
                                 int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
      continue;
    }
    if (type && *type == sarac::net::MsgType::AnimalKilled) {  // 0x13 -> FUN_004a4180
      if (auto m = sarac::net::decodeAnimalKilled(msg); m && world && m->station != me)
        world->applyAnimalKilled(m->animal, m->shredded,
                                 int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
      continue;
    }
    if (type && *type == sarac::net::MsgType::AnimalEvent) {  // 0x35 / 0x2C / 0xBB
      if (auto m = sarac::net::decodeAnimalEvent(msg); m && world)
        world->applyAnimalEvent(m->kind, m->animal, m->station, m->value,
                                int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
      continue;
    }
    if (type && *type == sarac::net::MsgType::AnimalSquareInfo) {  // 0x38 -> FUN_004a5a50
      if (auto m = sarac::net::decodeAnimalSquareInfo(msg); m && world)
        world->applyAnimalSquare(m->first, m->ages.data(), int(m->ages.size()));
      continue;
    }
    // A265: seabed objects of others, weapon effects, docking flights
    if (type && *type == sarac::net::MsgType::TerrainCells) {  // 0x19 (and one just taken, A265)
      if (auto m = sarac::net::decodeTerrainCells(msg); m && world)
        world->applyTerrainCells(m->area, m->cx, m->cz, m->radius, std::vector<long long>(m->keys.begin(), m->keys.end()));
      continue;
    }
    if (type && *type == sarac::net::MsgType::WeaponEffect) {  // 0x81 / 0x8A / 0xB0
      if (auto m = sarac::net::decodeWeaponEffect(msg); m && world) world->applyWeaponEffect(m->kind, m->station, m->value);
      continue;
    }
    if (type && *type == sarac::net::MsgType::Deposit) {  // 0x18 +1 / 0x19
      if (auto m = sarac::net::decodeDeposit(msg); m && world)
        world->applyDeposit(m->kind, m->id, m->item, sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])}, world->ownReport().pos),
                            m->points, m->home);
      continue;
    }
    if (type && *type == sarac::net::MsgType::LauncherShot) {  // 0xAE
      if (auto m = sarac::net::decodeLauncherShot(msg); m && world)
        world->launcherShotFrom(m->station, m->type, m->id, m->target == netC->welcome().station, m->stealth);
      continue;
    }
    if (type && *type == sarac::net::MsgType::CitySaracs) {  // 0x3E / 0x3F
      if (auto m = sarac::net::decodeCitySaracs(msg); m && world && cityLeave.waiting && m->city == cityLeave.sel) {
        for (const auto& p : m->pos)
          cityLeave.saracs.push_back(sarac::net::nearestImage({float(p[0]), float(p[1]), float(p[2])}, world->sub().pos));
        if (m->last) {  // FUN_004a5b10: count checked, FUN_004c0e10 picks the gate
          // A307 (I23): the server's choice (the same rule); without one or for an unknown gate the client draws itself
          if (m->inst != sarac::net::CitySaracs::kNoGate)
            exitGateChosen = world->setExitGate(cityLeave.city, m->inst, m->gate);
          if (!exitGateChosen && m->total == cityLeave.saracs.size())
            exitGateChosen = world->chooseExitGate(cityLeave.city, cityLeave.saracs);
          cityLeave.waiting = false;
        }
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::DockFlight) {  // 0x21
      if (auto m = sarac::net::decodeDockFlight(msg); m && world) world->applyDockFlight(m->inst, m->gate);
      continue;
    }
    // A263: police boats
    if (type && *type == sarac::net::MsgType::PoliceBoatState) {  // 0x28 / 0x9B / 0x29 / 0x2A
      if (auto m = sarac::net::decodePoliceBoatState(msg); m && world) {
        const int age = int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000));
        auto v = [](int16_t a, int16_t b, int16_t c) { return sarac::Vec3{a / 1024.0f, b / 1024.0f, c / 1024.0f}; };
        world->applyPoliceState(m->kind, m->city, m->boat, m->state, m->target,
                                sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                                                         world->ownReport().pos),
                                v(m->dir[0], m->dir[1], m->dir[2]), age);
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::PoliceDestroyed) {  // 0x3A -> FUN_004a5030
      if (auto m = sarac::net::decodePoliceDestroyed(msg); m && world)
        world->policeDestroyed(m->city, m->boat,
                               int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
      continue;
    }
    // A262: outposts
    if (type && *type == sarac::net::MsgType::OutpostInfo) {  // 0x41 -> FUN_004a5b70
      if (auto m = sarac::net::decodeOutpostInfo(msg); m && !m->request && world) {
        std::vector<std::array<int, 4>> boxes;
        std::vector<std::string> names;
        for (const auto& p : m->platforms) {
          boxes.push_back({p.box, p.damage, p.playerCity, p.rank});
          names.push_back(p.name);
        }
        world->applyOutpostInfo(m->outpost, m->home, boxes, names);
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::OutpostBox) {  // 0x42 / 0x43 / 0x44 / 0x45
      if (auto m = sarac::net::decodeOutpostBox(msg); m && world) {
        const bool own = m->station == me;
        if (m->stage == 0) {
          world->outpostLaunch(m->outpost, m->platform, m->city, own, m->refused,
                               sarac::Vec3{float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                               {m->dir[0], m->dir[1], m->dir[2]});
        } else if (!m->refused) {  // 0x45 FUN_004a6040: nothing (the box is lost)
          world->applyOutpostBox(m->outpost, m->platform, m->city, m->damage, m->playerCity, m->rank, m->name);
        }
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::OutpostDamage) {  // 0x70 -> FUN_004a7a20
      if (auto m = sarac::net::decodeOutpostDamage(msg); m && world)
        if (world->applyOutpostDamage(m->outpost, m->platform, m->damage, m->destroyed) &&
            front.currentOutpost == m->outpost && front.state() == FrontEnd::State::Department)
          front.leaveDepartment();  // docked there: the department closes (dialog +0x6C = 0)
      continue;
    }
    if (type && *type == sarac::net::MsgType::OutpostMission) {  // 0x73 / 0x75
      if (auto m = sarac::net::decodeOutpostMission(msg); m && world) world->outpostMission(m->outpost, m->city, m->start);
      continue;
    }
    if (type && *type == sarac::net::MsgType::OutpostAlarm) {  // 0x8F
      if (auto m = sarac::net::decodeOutpostAlarm(msg); m && world) world->outpostAlarm(m->outpost);
      continue;
    }
    if (type && *type == sarac::net::MsgType::OutpostPlayer) {  // 0x7B
      if (auto m = sarac::net::decodeOutpostPlayer(msg); m && world)
        world->outpostPlayer(m->outpost, m->platform, m->city, m->rank);
      continue;
    }
    if (type && *type == sarac::net::MsgType::TowerFire) {  // 0x5F -> FUN_004a7340 (A261)
      if (auto m = sarac::net::decodeTowerFire(msg); m && world && m->target == me)
        world->towerFire(m->refinery, m->place, m->upgrades);
      continue;
    }
    if (type && *type == sarac::net::MsgType::PoliceFire) {  // own: the server's police shot
      if (auto m = sarac::net::decodePoliceFire(msg); m && world && m->target == me) {
        const sarac::Vec3 p = sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                                                       world->ownReport().pos);
        world->policeFire(m->city, m->boat, p, sarac::Vec3{m->dir[0] / 1024.0f, m->dir[1] / 1024.0f, m->dir[2] / 1024.0f});
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::TowerKill) {  // 0x8D -> FUN_004a8890: kills + 1
      if (auto m = sarac::net::decodeTowerKill(msg); m && world) world->towerKilledPlayer();
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryUpgradePrices) {  // 0x83 -> FUN_004a82e0
      if (auto m = sarac::net::decodeRefineryUpgradePrices(msg)) {
        const bool own = world && m->refinery < world->refineries().refineries.size() &&
                         world->refineries().refineries[m->refinery].state == 1;
        std::array<int, 6> p{};
        for (int i = 0; i < 6; ++i) p[size_t(i)] = m->prices[size_t(i)];
        front.upgradePricesReceived(m->refinery, p, own);
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryName) {  // 0xA3 -> FUN_004a8e30 -> camera dialog event 0x17
      if (auto m = sarac::net::decodeRefineryName(msg); m && world && netCamName.first == m->refinery) {
        if (m->result == 0) {  // FUN_004d7b30 0x17 param 0: the camera is made (the name came with RefineryState)
          world->addCamera(netCamName.second);
        } else if (m->result == 1) {  // FUN_004d96e0: the name is taken
          char line[160];
          std::snprintf(line, sizeof line, front.catalog().text(389).c_str(), netCamName.second.c_str());
          world->showNetMessage(line);
        } else {  // not the owner: DLG_G_OK with text 625
          world->showNetMessage(front.catalog().text(625));
        }
        front.setCameras(front.player.cameras);
        netCamName = {-1, {}};
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::MoneyTransfer) {  // 0x25 kind 1 FUN_004a49a0 / 0x24 FUN_004efb10
      if (auto m = sarac::net::decodeMoneyTransfer(msg)) front.transferResult(m->result, m->amount, m->name);
      continue;
    }
    if (type && *type == sarac::net::MsgType::Camera) {  // 0x9E at the login
      if (auto m = sarac::net::decodeCamera(msg); m && m->kind == 2) {
        front.player.cameras.clear();  // online the server's list (A257)
        for (const auto& e : m->cameras) front.player.cameras.push_back(sarac::net::fromCameraEntry(e));
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::UpgradeLicence) {  // 0x88 / login data -> FUN_00516560
      if (auto m = sarac::net::decodeUpgradeLicence(msg)) front.setLicences(m->bits);
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryMailbox) {  // 0x63 -> FUN_004a7500
      if (auto m = sarac::net::decodeRefineryMailbox(msg); m && !m->request) {
        std::vector<FrontEnd::MailLine> lines;
        for (const auto& l : m->lines) lines.push_back({l.time, l.name, l.text});
        front.mailboxReceived(m->refinery, lines);
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryAlarm) {  // 0x8E -> FUN_004a88a0
      if (auto m = sarac::net::decodeRefineryAlarm(msg); m && world) world->refineryAttacked(m->refinery);
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryRepair) continue;  // 0x64 echo / 0x65 / 0x67: the state follows
    if (type && *type == sarac::net::MsgType::TransportInfo) {  // 0x6A / 0x69 / 0x6E / 0x9F / 0x6C / 0x78
      auto m = sarac::net::decodeTransportInfo(msg);
      if (!m || !world) continue;
      if (m->kind <= 1) {  // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960
        const bool fresh = world->startTransportNet(m->id, m->refinery, m->city, m->ageMs, (m->flags & 0x40) != 0);
        const auto& refs = world->refineries().refineries;
        if (fresh && m->kind == 0 && m->refinery < refs.size()) {
          const sarac::Refinery& rf = refs[m->refinery];
          auto fmt = [](std::string f, const std::string& a) {
            if (const auto p = f.find("%s"); p != std::string::npos) f.replace(p, 2, a);
            return f;
          };
          // text 390 (map square) to the players of the target city or of the refinery's city (Refinery_OwnerCity
          // FUN_00517520: own -> Player +0x3C1, other player / city -> +0x5C; asm 0x4a7727..0x4a7740)
          const int refCity = rf.state == 1 ? front.homeCity : rf.state == 2 || rf.state == 3 ? rf.ownerCity : -1;
          if (m->city == front.homeCity || refCity == front.homeCity) {
            const std::string sq = world->mapSquare(float(rf.x), float(rf.z));
            char buf[256];
            std::snprintf(buf, sizeof buf, front.catalog().text(390).c_str(), world->cityNameBySel(m->city).c_str(),
                          sq.size() > 0 ? sq[0] : ' ', sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
            world->showNetMessage(buf);
          }
          if ((m->flags & 0x60) == 0x60)  // the owner's automatic transport: texts 342 / 343 for 5000 ms (afterwards)
            world->showNetMessage(fmt(front.catalog().text(342), world->cityNameBySel(m->city)) + " " +
                                  fmt(front.catalog().text(343), rf.name));
        }
      } else if (m->kind == 2) {  // 0x6E FUN_004a79f0 -> FUN_00552bd0: the way time back (0x6F)
        if (const int ms = world->transportWayMs(m->id); ms > 0)
          netC->send(sarac::net::encode(sarac::net::TransportReport{1, m->id, 0, 0, ms, 0}), sarac::net::Delivery::Reliable);
      } else if (m->kind == 3) {
        world->transportAttacked(m->id);
      } else {
        world->transportDestroyedNet(m->id, m->goods);
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::RefineryBox) {  // 0x50 / 0x52 -> FUN_004a6770 / FUN_004a6a10
      if (auto m = sarac::net::decodeRefineryBox(msg); m && m->refused && world)
        world->refineryBoxRefused(m->refinery, m->place, m->level);
      continue;
    }
    if (type && *type == sarac::net::MsgType::Score) {  // 0x91: the server's score (Player +0x3C4)
      if (auto m = sarac::net::decodeScore(msg)) front.player.points = m->score;
      continue;
    }
    if (type && *type == sarac::net::MsgType::Money) {  // 0x25 FUN_004a49a0 / 0xA5 FUN_004a8e70
      if (auto m = sarac::net::decodeMoney(msg)) {
        front.moneyReceived(m->source, m->kind, m->amount, m->time, m->name);
        // FUN_004a49a0 case 5: at sea (DAT_005dbd44 == 0) the salary box 669/670 for 3000 ms (FUN_0043a880)
        if (m->source == 0x25 && m->kind == 5 && world && front.state() == sarac::FrontEnd::State::World)
          world->showNetMessage(front.catalog().text(669) + "\n" + front.catalog().text(670));
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::CityMission) {  // 0x72 FUN_004a7ae0 / 0x74 FUN_004a7b50
      if (auto m = sarac::net::decodeCityMission(msg)) {
        if (m->done) sarac::removeMission(m->city, m->item);
        else sarac::setMission({m->city, m->item, m->price, m->amount});
        if (world) world->radioMut().refreshNews();  // Radio_RefreshNews FUN_0041f9f0: text 259 of the city news
      }
      continue;
    }
    if (type && *type == sarac::net::MsgType::CityInfo) {  // original 0x0E -> FUN_004a80e0 (city +0x160 / +0x164)
      if (auto c = sarac::net::decodeCityInfo(msg))
        for (int k = 1; k <= 4; ++k) front.cityMembers[k] = c->members[k];
      continue;
    }
    if (type && *type == sarac::net::MsgType::CargoState) {  // original 0x04 -> FUN_004a47e0
      if (auto c = sarac::net::decodeCargoState(msg)) {
        if (int(c->shipClass) != front.player.shipClass) {
          front.player.shipClass = c->shipClass;
          front.loadShip();
        }
        const sarac::inv::Items items = sarac::net::fromCargo(*c);
        if (sarac::inv::apply(front.player, front.catalog(), items)) {
          front.player.credits = c->credits;
          // the server's ship parts (none known yet: the own ones are reported with the next change)
          if (c->hasShip && !sarac::inv::applyShip(front.player, front.catalog(), sarac::net::fromShipEntries(c->ship)))
            std::fprintf(stderr, "net: server ship parts do not fit the ship\n");
          netShipLast = c->hasShip ? sarac::inv::shipOf(front.player) : sarac::inv::Ship{};
          netCargoLast = sarac::inv::itemsOf(front.player);
          netCreditsLast = front.player.credits;
          netClassLast = front.player.shipClass;
          netCargoReady = true;
        } else {
          std::fprintf(stderr, "net: server inventory does not fit the cargo space\n");
        }
      }
      continue;
    }
    if (!type || !world) continue;
    if (*type == sarac::net::MsgType::HitsTaken) {
      if (auto h = sarac::net::decodeHits(msg, true)) {
        if (atSea)
          for (const auto& e : h->entries) world->applyRemoteHit(h->station, netC->peerName(h->station), e.kind, e.value, e.amount);
        netHitsApplied = std::max(netHitsApplied, h->seq);  // confirmed with the next cargo report
      }
    } else if (*type == sarac::net::MsgType::KillNotice) {
      if (auto n = sarac::net::decodeKillNotice(msg)) {
        // texts 40 "hat Dich zerstört", 41 "Du bist abgestürzt", 150 "Du tötetest"; third parties: own wording (A211)
        std::string t;
        if (n->victim == me) t = n->shooter ? n->shooterName + " " + world->text(40)
                                            : n->cause == 0x0E || n->cause == 0x12 ? world->text(41) : std::string();
        else if (n->shooter == me) t = world->text(150) + " " + n->victimName;
        else if (n->shooter) t = n->shooterName + " hat " + n->victimName + " zerst\xF6rt";
        else if (n->cause >= 0x0E) t = n->victimName + " wurde zerst\xF6rt";
        if (!t.empty()) world->showNetMessage(t);
        const auto peer = netC->peers().find(n->shooter);  // the shooter's team: his record +0x2BC (city)
        if (n->victim == me && atSea) world->serverDestroyed();  // the server's damage book destroyed it
        world->noteKillNotice(n->cause, n->shooter != 0, n->shooter == me, n->victim == me,
                              peer == netC->peers().end() ? 0 : int(peer->second.city));
      }
    } else if (*type == sarac::net::MsgType::WeaponEnded) {
      if (auto e = sarac::net::decodeWeaponEnded(msg); e && atSea)  // original 0x0F -> FUN_004a3290
        world->remoteWeaponEnded(e->station, e->type, e->id,
                                 sarac::net::nearestImage({float(e->pos[0]), float(e->pos[1]), float(e->pos[2])},
                                                          world->ownReport().pos));
    } else if (*type == sarac::net::MsgType::Mines) {  // the server's mines in sight (A216)
      if (auto l = sarac::net::decodeMineList(msg)) {  // also in the city: the server does not repeat them
        std::vector<World::ServerMine> ms;
        for (const auto& e : l->mines)
          ms.push_back({e.id, e.owner, e.kind,
                        sarac::net::nearestImage({float(e.pos[0]), float(e.pos[1]), float(e.pos[2])},
                                                 world->ownReport().pos),
                        (e.flags & sarac::net::MineManual) != 0, (e.flags & sarac::net::MineStealth) != 0,
                        (e.flags & sarac::net::MineFixed) != 0});
        world->applyServerMines(ms);
      }
    } else if (*type == sarac::net::MsgType::MineGone) {
      if (auto g = sarac::net::decodeMineGone(msg))
        world->serverMineGone(g->id,
                              sarac::net::nearestImage({float(g->pos[0]), float(g->pos[1]), float(g->pos[2])},
                                                       world->ownReport().pos),
                              g->exploded);
    } else if (*type == sarac::net::MsgType::DockRequest) {  // 0x1C -> FUN_004c0130
      if (auto d = sarac::net::decodeDockRequest(msg); d && atSea) {
        const Vec3 p = sarac::net::nearestImage({float(d->pos[0]), float(d->pos[1]), float(d->pos[2])},
                                                world->ownReport().pos);
        sarac::DockPose pose;
        pose.pos[0] = int(p.x);
        pose.pos[1] = int(p.y);
        pose.pos[2] = int(p.z);
        for (int k = 0; k < 3; ++k) {
          pose.fwd[k] = d->fwd[k];
          pose.up[k] = d->up[k];
        }
        world->dockRequestFrom(d->station, pose);
      }
    } else if (*type == sarac::net::MsgType::DockAccept) {  // 0x1D -> FUN_004c0610
      if (auto d = sarac::net::decodeDockAccept(msg); d && atSea) world->dockAcceptFrom(d->station);
    } else if (*type == sarac::net::MsgType::DockRelease) {  // 0xB8 -> FUN_004aa570
      if (auto d = sarac::net::decodeDockRelease(msg); d && atSea) world->dockReleaseFrom(d->station);
    } else if (*type == sarac::net::MsgType::TowRequest) {  // 0xA7 -> FUN_004a8ef0
      if (auto d = sarac::net::decodeTowRequest(msg); d && atSea) world->towRequestFrom(d->station);
    } else if (*type == sarac::net::MsgType::TowAnswer) {  // 0xA8 FUN_004a8f80 / 0xA9 FUN_004a8ff0
      if (auto d = sarac::net::decodeTowAnswer(msg); d && atSea) world->towAnswerFrom(d->station, d->accept);
    } else if (*type == sarac::net::MsgType::CityEntered) {  // 0x01 exit code 3 -> FUN_004a33c0
      if (auto d = sarac::net::decodeCityEntered(msg); d && atSea) {
        world->cityEnteredBy(d->station, d->city);
        world->ownerLeft(d->station);  // A215: 0x01 -> his copies end (torpedo copies explode)
      }
    } else if (*type == sarac::net::MsgType::TowRelease) {  // 0x2D -> FUN_004a5120
      if (auto d = sarac::net::decodeTowRelease(msg); d && atSea) world->towReleaseFrom(d->station);
    } else if (*type == sarac::net::MsgType::ChatRelay) {  // 0x08 -> Chat_AddMessage FUN_0041c740 (sender station)
      if (auto c = sarac::net::decodeChatRelay(msg); c && world) {
        world->radioReceive(c->channel, c->name, c->text, c->station);
        front.radioRefresh();  // radio screen open: FUN_004e7180 on every new message
        front.tradeRefresh();  // trade dialog open: FUN_004ed820(1000, 1000) from Chat_AddMessage (0x41c9d3)
      }
    } else if (*type == sarac::net::MsgType::Trade) {  // 0x2F..0x34 -> FUN_004a58d0..FUN_004a59c0 (React6)
      if (auto t = sarac::net::decodeTrade(msg); t && world && t->station == world->trade().partner()) {
        const auto& e = t->item;
        world->trade().receive(front.player, {t->kind, t->answer, t->amount,
                                              {e.bay, e.id, e.state, e.fill, e.ammo, e.damage, e.upgrades, e.packed}},
                               nowMs());
      }
    } else if (*type == sarac::net::MsgType::ChatPrivate) {  // 0x17 -> FUN_004a4260 -> FUN_0041ebb0
      if (auto c = sarac::net::decodeChatPrivate(msg); c && world) {
        // FUN_0041ebb0 (A237): "a dialog is open" = any front-end screen but the cockpit; at sea = not in a
        // city (+0x3CC); at an outpost (+0x3CD) every invitation is refused with kind 2
        front.setPrivateChat(&world->radioMut(), &world->privateChat());
        world->privateChat().receive(c->station, c->kind, c->room, c->name, nowMs(),
                                     front.privateDialogOpen(), world->jammed(), front.radioAtSea(),
                                     front.radioAtOutpost());
        front.radioRefresh();
      }
    } else if (*type == sarac::net::MsgType::ChatMember) {  // 0xB1 / 0xB2 -> FUN_004a9230 / FUN_004a92a0
      if (auto c = sarac::net::decodeChatMember(msg); c && world) {
        world->privateMember(c->station, c->name, c->joined != 0);
        front.radioRefresh();
      }
    } else if (*type == sarac::net::MsgType::ChatFound) {  // 0xB4 -> FUN_004a9310 -> event 0x2A (station)
      if (auto c = sarac::net::decodeChatFound(msg)) front.radioSearchAnswer(c->station, false);
    } else if (*type == sarac::net::MsgType::ChatNotFound) {  // 0xB5 -> FUN_004a9360 -> event 0x2A (0)
      if (auto c = sarac::net::decodeChatNotFound(msg)) front.radioSearchAnswer(0, c->busy != 0);
    } else if (*type == sarac::net::MsgType::ScoreList) {  // 0x23 answer + 0x11 kind 0 -> FUN_004c4c10
      if (auto l = sarac::net::decodeScoreList(msg)) {
        std::vector<FrontEnd::ScoreEntry> e;
        for (const auto& x : l->entries) e.push_back({x.name, x.rank, x.kills, x.downed, x.crashes, x.points});
        front.scoresReceived(e);
      }
    } else if (*type == sarac::net::MsgType::TeamScores) {
      if (auto s = sarac::net::decodeTeamScores(msg)) {  // 0x7E -> city +0x170/+0x174/+0x178 (Socrates mode 6)
        std::array<std::array<int, 3>, 4> t{};
        for (int k = 0; k < 4; ++k) t[size_t(k)] = {s->team[k].kills, s->team[k].losses, s->team[k].crashes};
        world->setTeamScores(t);
      }
    }
  }
  if (world && netC->state() == Client::State::Online) {
    // combat game (team combat 1 / free for all 2): arena from the server, start at a random free place in it
    // (Game_StartMode FUN_00475350, FUN_004a8110 -> FUN_00422460, FUN_004c0f00); docs/gameplay/24_multiplayer.md
    if (const auto& gi = netC->gameInfo(); (gi.gameMode == 1 || gi.gameMode == 2) && gi.dx > 0 && !world->combat()) {
      world->setCombatArena(gi.x0, gi.z0, gi.dx, gi.dz);
      world->setCombatWars(gi.gameMode, world->homeSelId());
      world->placeInArena();
    }
    // Net_SendDestroyed FUN_004ab7e0: exit code from the shooter and the damage type of the destroying hit
    uint16_t shooter = 0;
    if (int type = 10; world->takeDestroyedReport(shooter, type))
      netC->send(sarac::net::encode(sarac::net::destroyedReport(shooter == me ? 0 : shooter, type)),
                 sarac::net::Delivery::Reliable);
    // FUN_004ab7e0 case 0x11: 0x8D for a tower of another player's refinery (OpenSARAC after the destruction: the
    // server checks it against that)
    if (int tr = -1; world->takeTowerKill(tr) && tr >= 0 && tr < 256)
      netC->send(sarac::net::encode(sarac::net::TowerKill{uint8_t(tr), 0}), sarac::net::Delivery::Reliable);
    std::map<uint16_t, sarac::net::Hits> out;
    for (const auto& h : world->takeRemoteHits()) {
      auto& b = out[h.station];
      b.station = h.station;
      b.entries.push_back({uint8_t(h.kind), uint8_t(h.origin), uint8_t(h.zone), uint8_t(h.amount)});
      if (b.entries.size() == sarac::net::kMaxHitEntries) {
        netC->send(sarac::net::encode(b, false), sarac::net::Delivery::Reliable);
        b.entries.clear();
      }
    }
    for (auto& [st, b] : out)
      if (!b.entries.empty()) netC->send(sarac::net::encode(b, false), sarac::net::Delivery::Reliable);
    // environment damage the world dealt to the own SARAC, for the server's damage book - after
    // the ram hits (an own ram damage follows the server's acceptance of the ram)
    for (const auto& e : world->takeEnvHits())
      netC->send(sarac::net::encode(sarac::net::EnvHit{uint8_t(e.source), uint8_t(e.ref), uint8_t(e.kind),
                                                       uint8_t(e.zone), uint8_t(std::clamp(e.amount, 0, 255))}),
                 sarac::net::Delivery::Reliable);
    world->setNetMines(true);  // the server owns the mines while online (A216)
    for (const World::MineLaunch& l : world->takeMinesLaid()) {
      sarac::net::MineLay m;
      m.kind = uint8_t(l.kind);
      m.pos[0] = sarac::net::wrapWorld(l.pos.x);
      m.pos[1] = int32_t(std::lround(l.pos.y));
      m.pos[2] = sarac::net::wrapWorld(l.pos.z);
      m.yaw = sarac::net::packAngle(l.yaw);
      m.hspeed = uint16_t(std::clamp(l.hspeed, 0, 65535));
      m.damage = uint8_t(std::clamp(l.damage, 0, 255));
      m.flags = uint8_t((l.manual ? sarac::net::MineManual : 0) | (l.smart ? sarac::net::MineSmart : 0) |
                        (l.stealth ? sarac::net::MineStealth : 0));
      netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
    }
    if (world->takeMineIgnite()) netC->send(sarac::net::encodeMineIgnite(), sarac::net::Delivery::Reliable);
    for (const World::DockMessage& d : world->takeDockMessages()) {  // 0x1C / 0x1D / 0xB8
      if (d.kind == 0) {
        sarac::net::DockRequest r;
        r.station = d.station;
        r.pos[0] = sarac::net::wrapWorld(float(d.pose.pos[0]));
        r.pos[1] = d.pose.pos[1];
        r.pos[2] = sarac::net::wrapWorld(float(d.pose.pos[2]));
        for (int k = 0; k < 3; ++k) {
          r.fwd[k] = int16_t(std::clamp(d.pose.fwd[k], -1024, 1024));
          r.up[k] = int16_t(std::clamp(d.pose.up[k], -1024, 1024));
        }
        netC->send(sarac::net::encode(r), sarac::net::Delivery::Reliable);
      } else if (d.kind == 1) {
        netC->send(sarac::net::encode(sarac::net::DockAccept{d.station}), sarac::net::Delivery::Reliable);
      } else {
        netC->send(sarac::net::encode(sarac::net::DockRelease{d.station}), sarac::net::Delivery::Reliable);
      }
    }
    for (const World::TowMessage& t : world->takeTowMessages()) {  // 0xA7 / 0xA8 / 0xA9 / 0x2D
      if (t.kind == 0) netC->send(sarac::net::encode(sarac::net::TowRequest{t.station}), sarac::net::Delivery::Reliable);
      else if (t.kind == 3) netC->send(sarac::net::encode(sarac::net::TowRelease{t.station}), sarac::net::Delivery::Reliable);
      else netC->send(sarac::net::encode(sarac::net::TowAnswer{t.station, t.kind == 1}), sarac::net::Delivery::Reliable);
    }
    for (const auto& k : world->takePickups())  // before the cargo that holds the object
      netC->send(sarac::net::encode(sarac::net::Pickup{k.key, int16_t(k.item)}), sarac::net::Delivery::Reliable);
    for (const auto& r : world->takeTransportReports())  // 0x6B / 0x99 / 0x7A
      netC->send(sarac::net::encode(sarac::net::TransportReport{uint8_t(r.kind), r.id, 0, 0, r.value, r.mine}),
                 sarac::net::Delivery::Reliable);
    if (!netTransportsAsked) {  // 0x68 FUN_004ad150: the ships in flight for this world
      netTransportsAsked = true;
      netC->send(sarac::net::encode(sarac::net::TransportReport{5, 0, 0, 0, 0, 0}), sarac::net::Delivery::Reliable);
    }
    for (const WeaponGone& g : world->takeWeaponsGone()) {  // original 0x0F (FUN_004ac130)
      sarac::net::WeaponEnded e{0, g.type, g.id, {sarac::net::wrapWorld(g.pos.x), int32_t(std::lround(g.pos.y)),
                                                  sarac::net::wrapWorld(g.pos.z)}};
      netC->send(sarac::net::encode(e), sarac::net::Delivery::Reliable);
    }
    world->setNetChat(true);
    world->setRadioInCity(!front.radioAtSea());  // DAT_005dbd44: the city screens incl. the agents' room
    for (int k = 0; k < 6; ++k)  // FUN_0041c390 / FUN_0041e9a0 / FUN_0041ebb0 6/7 -> FUN_004ac2a0: 0x16 if changed
      if (world->radio().slotChannel(k) != netChatSlots[size_t(k)]) {
        netChatSlots[size_t(k)] = world->radio().slotChannel(k);
        netC->send(sarac::net::encode(sarac::net::ChatChannel{uint8_t(k), uint16_t(netChatSlots[size_t(k)])}),
                   sarac::net::Delivery::Reliable);
      }
    for (const auto& [ch, text] : world->takeRadioOut())  // FUN_004ac240: 0x08
      netC->send(sarac::net::encode(sarac::net::ChatSay{uint16_t(ch), text}), sarac::net::Delivery::Reliable);
    {  // trade with the docked partner: 0x2F..0x34 out (before the cargo report, so the server knows the answer first)
      sarac::Trade& tr = world->trade();
      tr.tick(nowMs());
      for (const auto& o : tr.takeOut())
        netC->send(sarac::net::encode(sarac::net::Trade{uint16_t(tr.partner()), uint8_t(o.kind), uint8_t(o.answer),
                                                       o.amount, sarac::net::toCargo(0, 0, {o.item}).items[0]}),
                   sarac::net::Delivery::Reliable);
      // mode 0x4002 (Player_DockRequested / the accepted request): the trade dialog opens; undocked: it closes
      if (tr.isOpen() && !front.tradeScreen() && front.state() == FrontEnd::State::World) {
        FrontEnd::TradeLink l;
        l.trade = &tr;
        if (const sarac::Radio::Person* p = world->radio().person(tr.partner())) l.partnerName = p->name;
        l.lines = [&] { return world->tradeLines(); };
        l.say = [&](const std::string& t) { world->tradeSay(t); };
        l.undock = [&] { if (world->dockingDevice()) world->toggleDockingDevice(false); };
        l.now = hooks_.now;
        front.openTradeAtSea(l);
      } else if (!tr.isOpen() && front.tradeScreen()) {
        front.leaveSeaCargo();
      } else if (front.tradeScreen() && tr.takeChanged()) {
        front.tradeRefresh();
      }
    }
    {  // private chat: timer (FUN_0041f010), 0x17 out (FUN_004ac2d0), cockpit messages (FUN_0043a880)
      sarac::PrivateChat& pc = world->privateChat();
      pc.tick(nowMs());
      for (const auto& o : pc.takeOut())
        netC->send(sarac::net::encode(sarac::net::ChatPrivate{uint16_t(o.station), uint8_t(o.kind), uint16_t(o.room), {}}),
                   sarac::net::Delivery::Reliable);
      const auto n = pc.takeNotice();
      if (!n.text.empty()) {
        if (n.ms > 0 && hooks_.showMsg) hooks_.showMsg(n.text, uint64_t(n.ms), false);
        else if (front.privateDialogOpen()) front.showOkBox(n.text);  // FUN_004797e0 over the open dialog
      }
      if (hooks_.cockpitQuestion) hooks_.cockpitQuestion(pc.cockpitQuestion());
      front.radioPrivatePoll();
    }
    // persons of the radio: the original asks with 0x10 for a new one (FUN_0041c620 -> FUN_004ab6c0) and enters the
    // answer 0x11 (bit 1) with FUN_0041c440; here the PlayerInfo of every station is known already (A234)
    {
      std::vector<std::tuple<int, std::string, int, int>> upd;
      for (const auto& p : world->radio().persons()) {
        if (p.id <= 0 || p.id >= Radio::kSavedId) continue;
        auto it = netC->peers().find(uint16_t(p.id));
        if (it == netC->peers().end()) continue;
        if (p.name != it->second.name || p.city != it->second.city || p.rank != it->second.rank)
          upd.emplace_back(p.id, it->second.name, it->second.city, it->second.rank);
      }
      for (const auto& [id, n, c, r] : upd) world->radioMut().setPersonInfo(id, n, c, r);
      if (!upd.empty()) front.radioRefresh();
    }
  }
  if (netC->state() == Client::State::Online) {  // city joined: exit code 3 before the cargo with the new credits
    for (int c : front.cityJoins)
      if (c >= 1 && c <= 4)
        netC->send(sarac::net::encode(sarac::net::Destroyed{0, sarac::net::CauseJoinCity, uint8_t(c)}),
                   sarac::net::Delivery::Reliable);
    front.cityJoins.clear();
    for (const auto& c : front.cityTrades) {  // original 0x20 right after the trade, before the cargo report
      sarac::net::CityTrade m;
      m.kind = uint8_t(c.t.kind);
      m.city = uint8_t(c.city);
      for (int k = 0; k < 4; ++k) m.parts[size_t(k)] = c.t.parts[size_t(k)];
      m.item = int16_t(c.t.item);
      m.slot = int16_t(c.t.slot);
      m.ammo = int16_t(c.t.ammo);
      m.fill = c.t.fill;
      m.amount = c.t.amount;
      m.price = c.t.price;
      m.outpost = uint8_t(std::clamp(c.outpost, 0, 12));  // byte 3 bits 4..7
      if (m.city >= 1 && m.city <= 6) netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
    }
    if (world)  // 0x4F / 0x51 / 0x53 (FUN_004acdd0 / FUN_004ace30 / FUN_004acea0), before the cargo report
      for (const auto& q : world->takeRefineryNet()) {
        if (q.refinery < 0 || q.refinery > 255 || q.place < 0 || q.place > 255) continue;
        if (q.kind == 3)  // 0x64 / 0x66 (FUN_004ad0f0 / FUN_004ad120)
          netC->send(sarac::net::encode(sarac::net::RefineryRepair{uint8_t(q.refinery), uint8_t(q.place), 0}),
                     sarac::net::Delivery::Reliable);
        else if (q.kind == 2)
          netC->send(sarac::net::encode(sarac::net::RefineryDamage{uint8_t(q.refinery), uint8_t(q.place),
                                                                    uint8_t(std::clamp(q.damage, 1, 255))}),
                     sarac::net::Delivery::Reliable);
        else
          netC->send(sarac::net::encode(sarac::net::RefineryBox{uint8_t(q.refinery), uint8_t(q.place),
                                                                 uint8_t(q.level), uint8_t(q.kind), false}),
                     sarac::net::Delivery::Reliable);
      }
    for (const auto& [r, change] : front.refineryAccountOut)  // 0x5B FUN_004aced0 (OWNERBOR, FUN_004faa50 0x2E)
      if (r >= 0 && r < 256)
        netC->send(sarac::net::encode(sarac::net::RefineryAccount{uint8_t(r), 0, change}), sarac::net::Delivery::Reliable);
    front.refineryAccountOut.clear();
    for (const auto& [r, in] : front.refineryVisits)  // 0x79 FUN_004ad2b0
      if (r >= 0 && r < 256)
        netC->send(sarac::net::encode(sarac::net::RefineryVisit{uint8_t(r), uint8_t(in ? 1 : 0)}), sarac::net::Delivery::Reliable);
    front.refineryVisits.clear();
    for (int r : front.stockRequests)  // 0x4C
      if (r >= 0 && r < 256) {
        sarac::net::RefineryStock q;
        q.refinery = uint8_t(r);
        q.request = true;
        netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
      }
    front.stockRequests.clear();
    for (const auto& [r, v] : front.regulatorsOut)  // 0x5D FUN_004acf00
      if (r >= 0 && r < 256) {
        sarac::net::RefineryRegulators q;
        q.refinery = uint8_t(r);
        for (int i = 0; i < 4; ++i) q.regulators[i] = int16_t(std::clamp(v[size_t(i)], -100, 999));
        netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
      }
    front.regulatorsOut.clear();
    for (const auto& g : front.goodsOut) {  // 0x77 FUN_004ad220 / 0x76 FUN_004ad280
      if (g.refinery < 0 || g.refinery >= 256 || g.op.bay < 0 || g.op.bay >= 256) continue;
      if (g.op.before != netCargoLast || g.op.creditsBefore != netCreditsLast) {  // the cargo the action starts from
        netC->send(sarac::net::encode(sarac::net::toCargo(g.op.creditsBefore, front.player.shipClass, g.op.before)),
                   sarac::net::Delivery::Reliable);
        netCargoLast = g.op.before;
        netCreditsLast = g.op.creditsBefore;
      }
      netC->send(sarac::net::encode(sarac::net::RefineryGoods{uint8_t(g.refinery), uint8_t(g.op.op), uint8_t(g.op.bay),
                                                              uint8_t(g.op.all ? 1 : 0), uint16_t(std::max(g.op.item, 0)),
                                                              int16_t(g.op.field)}),
                 sarac::net::Delivery::Reliable);
      netCargoLast.clear();  // the result follows with the next cargo report
      netCreditsLast = -1;
    }
    front.goodsOut.clear();
    for (const auto& [r, q] : front.queueOut)  // 0x82 FUN_004ad530
      if (r >= 0 && r < 256) {
        sarac::net::RefineryQueue m;
        m.refinery = uint8_t(r);
        for (const auto& o : q) m.orders.push_back({o.itemId, o.count, o.mask});
        netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
    front.queueOut.clear();
    if (world) {  // the world's reports (the animals, terrain, effects, launchers, docking, police, outposts)
      for (const auto& a : world->takeAnimalNet()) {  // 0x12 / 0x14 / 0x95 / 0x13 / 0x35 / 0xBB / 0x37
        using namespace sarac::net;
        const int64_t t = netC->clock().serverTime(now);
        const uint16_t id = uint16_t(std::clamp(a.animal, 0, 65535));
        if (a.kind == 0 || a.kind == 3 || a.kind == 4 || a.kind == 10) {
          AnimalAttack m{uint8_t(a.kind == 10 ? 5 : a.kind), id, me, t - a.ageMs};
          m.pos[0] = wrapWorld(a.pos.x);  // the animal's pose (ask / secondary / started), the collision (end)
          m.pos[1] = int32_t(a.pos.y);
          m.pos[2] = wrapWorld(a.pos.z);
          m.dir[0] = int16_t(a.dir.x);
          m.dir[1] = int16_t(a.dir.y);
          m.dir[2] = int16_t(a.dir.z);
          m.reason = a.kind == 3 && a.value == 1 ? 1 : 0;
          netC->send(encode(m), Delivery::Reliable);
        } else if (a.kind == 5) {
          AnimalKilled k;
          k.animal = id;
          k.station = me;
          k.time = t;
          k.pos[0] = wrapWorld(a.pos.x);
          k.pos[1] = int32_t(a.pos.y);
          k.pos[2] = wrapWorld(a.pos.z);
          auto row = [](const sarac::Vec3& v, int16_t o[3]) {
            o[0] = int16_t(std::lround(v.x * 1024));
            o[1] = int16_t(std::lround(v.y * 1024));
            o[2] = int16_t(std::lround(v.z * 1024));
          };
          row(a.dir, k.dir);
          row(a.up, k.up);
          k.shredded = a.shredded;
          netC->send(encode(k), Delivery::Reliable);
        } else if (a.kind == 6 || a.kind == 7 || a.kind == 9) {  // 0x35 / 0xBB / 0x2C
          netC->send(encode(AnimalEvent{uint8_t(a.kind == 6 ? 0 : a.kind == 9 ? 1 : 2), id, me, uint16_t(std::clamp(a.value, 0, 65535)), t}),
                     Delivery::Reliable);
        } else if (a.kind == 8) {
          netC->send(encode(AnimalSquare{id}), Delivery::Reliable);
        }
      }
      if (sarac::Vec3 at; world->takeTerrainAsk(at)) {  // 0x36
        using namespace sarac::net;
        sarac::net::TerrainCellsRequest r;
        r.pos[0] = wrapWorld(at.x);
        r.pos[1] = int32_t(at.y);
        r.pos[2] = wrapWorld(at.z);
        netC->send(encode(r), Delivery::Reliable);
      }
      for (const auto& e : world->takeEffectNet())  // 0x81 / 0x8A / 0xB0 (the value is the server's)
        netC->send(encode(sarac::net::WeaponEffect{uint8_t(e.kind), me, 0}), sarac::net::Delivery::Reliable);
      for (const auto& l : world->takeLauncherShots()) {  // 0xAE
        sarac::net::LauncherShot o;
        o.station = me;
        o.target = l.target;
        o.type = l.type;
        o.id = l.id;
        o.stealth = l.stealth;
        o.pos = {sarac::net::wrapWorld(l.pos.x), int32_t(l.pos.y), sarac::net::wrapWorld(l.pos.z)};
        for (int k = 0; k < 3; ++k) o.dir[size_t(k)] = int16_t(std::lround((&l.dir.x)[k] * 1024));
        netC->send(encode(o), sarac::net::Delivery::Reliable);
      }
      for (const auto& [inst, gate] : world->takeDockNet())  // 0x21
        netC->send(encode(sarac::net::DockFlight{me, uint16_t(inst), uint8_t(gate)}), sarac::net::Delivery::Reliable);
      for (const auto& p : world->takePoliceNet()) {  // 0x27 / 0x9A, 0x2B, 0x29, 0x2A, 0x39, 0x98
        using namespace sarac::net;
        const uint8_t c = uint8_t(p.city), b = uint8_t(p.boat);
        if (p.kind == 0) {
          netC->send(encode(PoliceRequest{c, uint8_t(p.mask)}), Delivery::Reliable);
        } else if (p.kind == 1) {
          netC->send(encode(PoliceLeave{c, b}), Delivery::Reliable);
        } else if (p.kind <= 3) {
          PoliceBoatState m;
          m.kind = uint8_t(p.kind == 2 ? 1 : 2);
          m.city = c;
          m.boat = b;
          m.state = uint8_t(p.kind == 2 ? 2 : 3);
          m.target = me;
          m.pos[0] = wrapWorld(p.pos.x);
          m.pos[1] = int32_t(p.pos.y);
          m.pos[2] = wrapWorld(p.pos.z);
          m.dir[0] = int16_t(std::lround(p.dir.x * 1024));
          m.dir[1] = int16_t(std::lround(p.dir.y * 1024));
          m.dir[2] = int16_t(std::lround(p.dir.z * 1024));
          m.time = netC->clock().serverTime(now);
          netC->send(encode(m), Delivery::Reliable);
        } else {
          netC->send(encode(PoliceDamage{c, b, uint8_t(std::clamp(p.damage, 0, 255)), p.kind == 5, uint8_t(p.band),
                                         p.mineId}),
                     Delivery::Reliable);
        }
      }
      for (const auto& o : world->takeOutpostNet()) {  // 0x42 / 0x44 / 0x46
        if (o.kind == 2) {
          netC->send(sarac::net::encode(sarac::net::OutpostDamage{uint8_t(o.outpost), uint8_t(o.platform),
                                                                  uint8_t(std::clamp(o.damage, 0, 255)), false, 0}),
                     sarac::net::Delivery::Reliable);
          continue;
        }
        sarac::net::OutpostBox m;
        m.outpost = uint8_t(o.outpost);
        m.platform = uint8_t(o.platform);
        m.city = uint8_t(o.city);
        m.stage = uint8_t(o.kind);
        m.damage = uint8_t(std::clamp(o.damage, 0, 255));
        m.pos = {int32_t(o.pos.x), int32_t(o.pos.y), int32_t(o.pos.z)};
        m.dir = {int16_t(o.dir[0]), int16_t(o.dir[1]), int16_t(o.dir[2])};
        netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
    }
    for (const auto& [r, p] : front.upgradePricesOut)  // 0x83 FUN_004ad600
      if (r >= 0 && r < 256) {
        sarac::net::RefineryUpgradePrices m;
        m.refinery = uint8_t(r);
        for (int i = 0; i < 6; ++i) m.prices[size_t(i)] = std::clamp(p[size_t(i)], 0, sarac::net::kMaxUpgradePrice);
        netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
    front.upgradePricesOut.clear();
    if (world)
      for (const auto& [set, cam] : world->takeCameraNet()) {  // 0x9C / 0x9D
        sarac::net::Camera m;
        m.kind = set ? 0 : 1;
        m.cameras = {sarac::net::toCameraEntry(cam)};
        netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
    for (const auto& [bits, city] : front.licenceOut)  // 0x88 with the city
      netC->send(sarac::net::encode(sarac::net::UpgradeLicence{uint8_t(bits & 0x3F), uint8_t(std::clamp(city, 0, 6))}),
                 sarac::net::Delivery::Reliable);
    front.licenceOut.clear();
    for (const auto& o : front.purchaseOut) {  // the state before the purchase, then the purchase
      if (o.items != netCargoLast || o.ship != netShipLast || o.credits != netCreditsLast || o.shipClass != netClassLast) {
        auto cs = sarac::net::toCargo(o.credits, o.shipClass, o.items, o.ship);
        cs.hitsApplied = netHitsApplied;
        netHitsSent = netHitsApplied;
        netC->send(sarac::net::encode(cs), sarac::net::Delivery::Reliable);
        netCargoLast = o.items;
        netShipLast = o.ship;
        netCreditsLast = o.credits;
        netClassLast = o.shipClass;
      }
      netC->send(sarac::net::encode(sarac::net::Purchase{uint8_t(o.kind), uint8_t(std::clamp(o.city, 0, 6)),
                                                         int16_t(o.slot), o.level, o.x, o.z}),
                 sarac::net::Delivery::Reliable);
    }
    front.purchaseOut.clear();
    for (const auto& [amount, name] : front.transferOut)  // 0x25 kind 1 FUN_004ac6e0
      netC->send(sarac::net::encode(sarac::net::MoneyTransfer{0, amount, name.substr(0, 32)}),
                 sarac::net::Delivery::Reliable);
    front.transferOut.clear();
    for (const auto& [r, city] : front.transportCalls)  // 0x6D FUN_004ad1a0
      if (r >= 0 && r < 256 && city >= 1 && city <= 4)
        netC->send(sarac::net::encode(sarac::net::TransportReport{0, 0, uint8_t(r), uint8_t(city), 0, 0}),
                   sarac::net::Delivery::Reliable);
    front.transportCalls.clear();
    for (const auto& a : front.refineryActions)  // 0x80 FUN_004ad4e0 / 0x7D FUN_004ad4b0
      if (a.refinery >= 0 && a.refinery < 256)
        netC->send(sarac::net::encode(sarac::net::RefineryOwnerAction{uint8_t(a.refinery), uint8_t(a.action),
                                                                       uint8_t(a.value ? 1 : 0)}),
                   sarac::net::Delivery::Reliable);
    front.refineryActions.clear();
    for (int r : front.mailboxRequests)  // 0x62 FUN_004ad0b0
      if (r >= 0 && r < 256) {
        sarac::net::RefineryMailbox q;
        q.refinery = uint8_t(r);
        q.request = true;
        netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
      }
    front.mailboxRequests.clear();
    for (const auto& [r, text] : front.mailboxPosts)  // 0x61 FUN_004ad060
      if (r >= 0 && r < 256)
        netC->send(sarac::net::encode(sarac::net::RefineryPost{uint8_t(r), text.substr(0, 255)}), sarac::net::Delivery::Reliable);
    front.mailboxPosts.clear();
    for (const auto& rep : front.mailboxReports)  // 0x97 FUN_004adb20 + 0x96 FUN_004adac0
      if (rep.refinery >= 0 && rep.refinery < 256)
        netC->send(sarac::net::encode(sarac::net::RefineryReport{uint8_t(rep.refinery), rep.subject.substr(0, 64), rep.times}),
                   sarac::net::Delivery::Reliable);
    front.mailboxReports.clear();
    for (const auto& e : netScoreEvents) netC->send(sarac::net::encode(e), sarac::net::Delivery::Reliable);
    netScoreEvents.clear();
    for (uint32_t h : front.salaryRequests)  // original 0x92 FUN_004ad900 (Salary_Pay FUN_004c4590)
      if (h > 0) netC->send(sarac::net::encode(sarac::net::SalaryRequest{h}), sarac::net::Delivery::Reliable);
  }
  front.cityTrades.clear();
  front.salaryRequests.clear();
  front.online = netC->state() == Client::State::Online;
  if (world && world->netRefineries() != front.online) world->setNetRefineries(front.online);
  if (world && world->netDepth() != front.online) world->setNetDepth(front.online);
  if (front.online && !sarac::pointsSink())
    sarac::pointsSink() = [this](int e, int i, bool x) {  // FUN_004ad8c0 (0x90) instead of the own sum
      netScoreEvents.push_back(sarac::net::ScoreEvent{uint8_t(e), x, uint16_t(std::clamp(i, 0, 0xFFFF))});
    };
  else if (!front.online && sarac::pointsSink())
    sarac::pointsSink() = nullptr;
  if (netC->state() == Client::State::Online && netCargoReady && now - netCargoSentMs >= 250) {
    // own changes go to the server (original Net_SendCargoSpace FUN_004ac4d0 at the city / exit points)
    sarac::inv::Items items = sarac::inv::itemsOf(front.player);
    sarac::inv::Ship ship = sarac::inv::shipOf(front.player);
    if (items != netCargoLast || ship != netShipLast || front.player.credits != netCreditsLast ||
        front.player.shipClass != netClassLast || netHitsApplied != netHitsSent) {
      if (world) for (const auto& k : world->takePickups())
        netC->send(sarac::net::encode(sarac::net::Pickup{k.key, int16_t(k.item)}), sarac::net::Delivery::Reliable);
      auto cs = sarac::net::toCargo(front.player.credits, front.player.shipClass, items, ship);
      cs.hitsApplied = netHitsApplied;
      netHitsSent = netHitsApplied;
      netC->send(sarac::net::encode(cs), sarac::net::Delivery::Reliable);
      netCargoLast = std::move(items);
      netShipLast = std::move(ship);
      netCreditsLast = front.player.credits;
      netClassLast = front.player.shipClass;
      netCargoSentMs = now;
    }
  }
  if (netC->state() != Client::State::Online || !atSea) {
    netC->clearOwnState();
    netHasLast = false;
    if (world) {
      world->setRemoteSubs({});
      world->clearRemoteWeapons();  // only cleared: no owner left the game (0x01)
      world->takeWeaponsGone();
      world->setNetMines(netC->state() == Client::State::Online);
      // online the radio stays with the server off the sea as well: the radio screen and the agents' room of a city
      // (A54) send their lines with the next frame (0x08 FUN_004ac240)
      if (netC->state() != Client::State::Online) {
        world->setNetChat(false);
        world->takeRadioOut();
      }
      if (netC->state() != Client::State::Online) world->clearServerMines();
      world->takeMinesLaid();
      world->takeMineIgnite();
      world->takeDockMessages();
      world->takeTowMessages();
      if (netC->state() != Client::State::Online) world->takePickups();
      world->takeTransportReports();
    }
    netTransportsAsked = false;
    return;
  }
  RemoteReport own = world->ownReport();
  // a jump (teleporter, dock exit, respawn) is reported as such; the server accepts it without the speed check (A208)
  const Vec3 d = own.pos - netLastPos;
  if (netPlaced ||
      (netHasLast && std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > 5000.0f * float(now - netLastMs) / 1000.0f + 2000.0f))
    own.teleported = true;
  netPlaced = false;
  netLastPos = own.pos;
  netLastMs = now;
  netHasLast = true;
  {
    sarac::net::SubState ss = sarac::net::toSubState(own);
    const int64_t t = netC->clock().serverTime(now);
    for (const auto& e : world->policeEscorts()) {  // stepInfo 0x40 (FUN_00470ba0)
      sarac::net::PoliceEscort pe;
      pe.city = uint8_t(e.city);
      pe.boat = uint8_t(e.boat);
      pe.pos[0] = sarac::net::wrapWorld(e.pos.x);
      pe.pos[1] = int32_t(e.pos.y);
      pe.pos[2] = sarac::net::wrapWorld(e.pos.z);
      pe.dir[0] = int16_t(std::lround(e.dir.x * 1024));
      pe.dir[1] = int16_t(std::lround(e.dir.y * 1024));
      pe.dir[2] = int16_t(std::lround(e.dir.z * 1024));
      pe.time = t;
      ss.escorts.push_back(pe);
    }
    netC->setOwnState(ss);
  }
  if (auto c = netC->takeCorrection())  // the server has the last word: back to the last accepted state
    world->setSubWorldPose(float(c->pos[0]), float(c->pos[1]), float(c->pos[2]), sarac::net::unpackAngle(c->yaw));
  netC->pruneOthers(now);
  const int64_t netNow = netC->clock().serverTime(now);
  for (const auto& [st, o] : netC->others()) remotes.report(sarac::net::toReport(st, o.state), netNow);
  // FUN_00526660: each 20 ms step corrected by the ground / ceiling where the previous one left the proxy (A209)
  for (const World::ProxyLift& l : world->takeProxyLifts()) remotes.lift(l.station, float(l.dy));  // A223
  remotes.update(netNow, RemoteSubs::kDropMs, [&](const sarac::RemoteReport& r, const sarac::Vec3& p) {
    return world->remoteGroundStep(r.shipClass, r.yaw, r.pitch, r.roll, p);
  });
  std::vector<RemoteSubs::View> views = remotes.views();
  for (auto& v : views) {
    v.pos = sarac::net::nearestImage(v.pos, own.pos);
    if (auto p = netC->peers().find(v.station); p != netC->peers().end())
      sarac::setProxyInfo(v, p->second.name, p->second.city, p->second.rank, p->second.cityFlags,
                          p->second.beaconFlags);
  }
  world->setRemoteSubs(views);
  world->setOwnStation(netC->welcome().station);
  std::vector<World::RemoteWeapons> weapons;  // stepInfo copies of the stations still reporting
  for (const auto& [st, o] : netC->others()) {
    World::RemoteWeapons w{st, o.state.netTime, int(std::clamp<int64_t>(netNow - o.state.netTime, 0, 3000)), {}, {}};
    for (const auto& e : o.state.weapons) {
      WeaponStep step = sarac::net::toStep(e);
      step.pos = sarac::net::nearestImage(step.pos, own.pos);
      w.steps.push_back(step);
    }
    w.kingpin = sarac::net::toReport(st, o.state).kingpin;  // entry 0xFF: hangs at the owner, no position
    weapons.push_back(std::move(w));
    for (const auto& e : o.state.escorts) {  // stepInfo 0x40 -> FUN_00470b50
      const sarac::Vec3 p = sarac::net::nearestImage({float(e.pos[0]), float(e.pos[1]), float(e.pos[2])}, own.pos);
      world->policeEscort(st, e.city, e.boat, p, {e.dir[0] / 1024.0f, e.dir[1] / 1024.0f, e.dir[2] / 1024.0f},
                          int(std::clamp<int64_t>(netNow - e.time, 0, 600000)));
    }
  }
  world->syncRemoteWeapons(weapons);
  // A215: 0x01 for a station that left the game (PlayerInfo without a name): its copies end, the torpedo
  // copies with their explosion (FUN_004a33c0); a station only out of sight keeps its copies flying
  std::vector<uint16_t> left;
  for (const auto& c : world->weaponCopies())
    if (!netC->peers().count(c.station) && std::find(left.begin(), left.end(), c.station) == left.end())
      left.push_back(c.station);
  for (uint16_t st : left) world->ownerLeft(st);
}

}  // namespace sarac
