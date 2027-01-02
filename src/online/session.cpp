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

// A306 (own): the server's version answer says who has to update - the player (the server is newer) or the server's
// operator (it is older) - with the download page the server names, else the project's release page
std::vector<FrontEnd::NoteLine> OnlineSession::versionNote(const std::string& rejectText, int ownProtocol,
                                                           const std::string& ownProgram) {
  const auto reject = net::parseVersionReject(rejectText);
  if (!reject || reject->protocol == ownProtocol) return {{"login.version", {}}};
  const std::string server = reject->program.empty() ? "?" : reject->program;
  const std::string url = reject->download.empty() ? std::string(OPENSARAC_RELEASES_URL) : reject->download;
  if (reject->protocol > ownProtocol) return {{"login.update", {server, ownProgram}}, {"login.download", {url}}};
  return {{"login.older", {server, ownProgram}}, {"login.download", {std::string(OPENSARAC_RELEASES_URL)}}};
}

// the radio screen's link (FUN_004795e0 -> Chat_Handler FUN_004e8ad0): Strg+R at sea and, online, the agents' room
// of a city (A54)
void OnlineSession::fillRadioLink(FrontEnd::RadioLink& link) {
  std::unique_ptr<World>& world = world_;
  link.radio = &world->radioMut();
  link.combat = world->combat();
  link.jammed = world->jammed();  // DAT_00603b64: own jammer or one of the others (FUN_0041f230)
  link.ownJammer = world->jamming();  // DAT_00603b60
  link.descrambler = world->descrambler();
  link.ownCity = world->radio().ownCity();  // team in team combat
  link.square = world->mapSquare(world->subPos().x, world->subPos().z);
  link.say = [&](const std::string& text) { world->radioSay(text); };
  const bool online = netC && netC->state() == sarac::net::Client::State::Online;
  if (online) {  // private chat (FUN_004e4b00)
    link.priv = &world->privateChat();
    link.ownStation = netC->welcome().station;
    link.invite = [&](int st) { world->privateChat().open(st, nowMs(), world->jammed()); };
    link.report = [&](const sarac::PlayerReport::Out& report) {  // 0x93 / 0x94 (FUN_0041f720)
      if (netC && netC->state() == sarac::net::Client::State::Online)
        netC->send(sarac::net::encode(
                       sarac::net::ReportPlayer{uint16_t(report.station), report.about, report.subject, report.lines}),
                   sarac::net::Delivery::Reliable);
    };
    link.find = [&](const std::string& name) {  // DAT_005c6010: 0xB3 FUN_004ae0c0
      if (netC && netC->state() == sarac::net::Client::State::Online)
        netC->send(sarac::net::encode(sarac::net::ChatFind{name}), sarac::net::Delivery::Reliable);
    };
  }
}

// Agententreff in SEL_DEP: online the radio screen with CHAT_CIT / CHAT_PIR, offline (false) the AgentMeet
bool OnlineSession::cityRadio(FrontEnd::RadioLink& link) {
  if (!world_ || !online() || world_->combat()) return false;
  fillRadioLink(link);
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
  takeEnteredPassword();
  if (netC->state() == Client::State::NeedPassword && front.state() != FrontEnd::State::NetEnter) {  // Esc
    netC->leave();
    netC.reset();
    netState = Client::State::Idle;
    return;
  }
  if (netC->state() != netState) followConnectionState();
  enterServerGame();
  const bool atSea = world && front.seaPlaced();
  if (netState == Client::State::Online) askCityPrices(now, atSea);
  const uint16_t me = netC->welcome().station;
  handleInbox(now, atSea);
  if (world && netC->state() == Client::State::Online) {
    enterCombatArena();
    sendCombatReports(me);
    sendMineReports();
    sendDockAndTowReports();
    sendPickupAndTransportReports();
    syncRadioChannels();
    syncTrade();
    syncPrivateChat();
    syncRadioPersons();
  }
  if (netC->state() == Client::State::Online) {
    sendCityReports();
    sendRefineryReports();
    if (world) {
      sendAnimalReports(now, me);
      sendEffectReports(me);
      sendPoliceReports(now, me);
      sendOutpostReports();
    }
    sendPurchaseReports();
    sendRefineryOwnerReports();
    sendScoreAndSalaryReports();
  }
  syncOnlineFlags();
  sendCargoReport(now);
  if (netC->state() != Client::State::Online || !atSea) {
    leaveSea();
    return;
  }
  const RemoteReport own = reportOwnState(now);
  updateRemotes(now, own);
}

void OnlineSession::enterCombatArena() {
  std::unique_ptr<World>& world = world_;
  // combat game (team combat 1 / free for all 2): arena from the server, start at a random free place in it
  // (Game_StartMode FUN_00475350, FUN_004a8110 -> FUN_00422460, FUN_004c0f00); docs/gameplay/24_multiplayer.md
  if (const auto& gi = netC->gameInfo(); (gi.gameMode == 1 || gi.gameMode == 2) && gi.dx > 0 && !world->combat()) {
    world->setCombatArena(gi.x0, gi.z0, gi.dx, gi.dz);
    world->setCombatWars(gi.gameMode, world->homeSelId());
    world->placeInArena();
  }
}

// the own destruction, a tower kill, the hits on others and the environment damage to the own SARAC
void OnlineSession::sendCombatReports(uint16_t me) {
  std::unique_ptr<World>& world = world_;
  // Net_SendDestroyed FUN_004ab7e0: exit code from the shooter and the damage type of the destroying hit
  uint16_t shooter = 0;
  if (sarac::DamageKind kind = sarac::DamageKind::Collision; world->takeDestroyedReport(shooter, kind))
    netC->send(sarac::net::encode(sarac::net::destroyedReport(shooter == me ? 0 : shooter, kind)),
               sarac::net::Delivery::Reliable);
  // FUN_004ab7e0 case 0x11: 0x8D for a tower of another player's refinery (OpenSARAC after the destruction: the
  // server checks it against that)
  if (int tr = -1; world->takeTowerKill(tr) && tr >= 0 && tr < 256)
    netC->send(sarac::net::encode(sarac::net::TowerKill{uint8_t(tr), 0}), sarac::net::Delivery::Reliable);
  std::map<uint16_t, sarac::net::Hits> out;
  for (const auto& hit : world->takeRemoteHits()) {
    auto& batch = out[hit.station];
    batch.station = hit.station;
    batch.entries.push_back({hit.kind, uint8_t(hit.origin), uint8_t(hit.zone), uint8_t(hit.amount)});
    if (batch.entries.size() == sarac::net::kMaxHitEntries) {
      netC->send(sarac::net::encode(batch, false), sarac::net::Delivery::Reliable);
      batch.entries.clear();
    }
  }
  for (auto& [st, batch] : out)
    if (!batch.entries.empty()) netC->send(sarac::net::encode(batch, false), sarac::net::Delivery::Reliable);
  // environment damage the world dealt to the own SARAC, for the server's damage book - after
  // the ram hits (an own ram damage follows the server's acceptance of the ram)
  for (const auto& envHit : world->takeEnvHits())
    netC->send(
        sarac::net::encode(sarac::net::EnvHit{uint8_t(envHit.source), uint8_t(envHit.ref), envHit.kind,
                                              uint8_t(envHit.zone), uint8_t(std::clamp(envHit.amount, 0, 255))}),
        sarac::net::Delivery::Reliable);
}

// the mines the server owns while online: laid and ignited ones
void OnlineSession::sendMineReports() {
  std::unique_ptr<World>& world = world_;
  world->setNetMines(true);  // the server owns the mines while online (A216)
  for (const World::MineLaunch& launch : world->takeMinesLaid()) {
    sarac::net::MineLay mineLay;
    mineLay.kind = uint8_t(launch.kind);
    mineLay.pos[0] = sarac::net::wrapWorld(launch.pos.x);
    mineLay.pos[1] = int32_t(std::lround(launch.pos.y));
    mineLay.pos[2] = sarac::net::wrapWorld(launch.pos.z);
    mineLay.yaw = sarac::net::packAngle(launch.yaw);
    mineLay.hspeed = uint16_t(std::clamp(launch.hspeed, 0, 65535));
    mineLay.damage = uint8_t(std::clamp(launch.damage, 0, 255));
    mineLay.flags =
        uint8_t((launch.manual ? sarac::net::MineManual : 0) | (launch.smart ? sarac::net::MineSmart : 0) |
                (launch.stealth ? sarac::net::MineStealth : 0));
    netC->send(sarac::net::encode(mineLay), sarac::net::Delivery::Reliable);
  }
  if (world->takeMineIgnite()) netC->send(sarac::net::encodeMineIgnite(), sarac::net::Delivery::Reliable);
}

// docking and towing between SARACs
void OnlineSession::sendDockAndTowReports() {
  std::unique_ptr<World>& world = world_;
  for (const World::DockMessage& dockMsg : world->takeDockMessages()) {  // 0x1C / 0x1D / 0xB8
    if (dockMsg.kind == 0) {
      sarac::net::DockRequest dockRequest;
      dockRequest.station = dockMsg.station;
      dockRequest.pos[0] = sarac::net::wrapWorld(float(dockMsg.pose.pos[0]));
      dockRequest.pos[1] = dockMsg.pose.pos[1];
      dockRequest.pos[2] = sarac::net::wrapWorld(float(dockMsg.pose.pos[2]));
      for (int k = 0; k < 3; ++k) {
        dockRequest.fwd[k] = int16_t(std::clamp(dockMsg.pose.fwd[k], -1024, 1024));
        dockRequest.up[k] = int16_t(std::clamp(dockMsg.pose.up[k], -1024, 1024));
      }
      netC->send(sarac::net::encode(dockRequest), sarac::net::Delivery::Reliable);
    } else if (dockMsg.kind == 1) {
      netC->send(sarac::net::encode(sarac::net::DockAccept{dockMsg.station}), sarac::net::Delivery::Reliable);
    } else {
      netC->send(sarac::net::encode(sarac::net::DockRelease{dockMsg.station}), sarac::net::Delivery::Reliable);
    }
  }
  for (const World::TowMessage& towMsg : world->takeTowMessages()) {  // 0xA7 / 0xA8 / 0xA9 / 0x2D
    if (towMsg.kind == 0)
      netC->send(sarac::net::encode(sarac::net::TowRequest{towMsg.station}), sarac::net::Delivery::Reliable);
    else if (towMsg.kind == 3)
      netC->send(sarac::net::encode(sarac::net::TowRelease{towMsg.station}), sarac::net::Delivery::Reliable);
    else
      netC->send(sarac::net::encode(sarac::net::TowAnswer{towMsg.station, towMsg.kind == 1}),
                 sarac::net::Delivery::Reliable);
  }
}

// objects taken, transport ships, the weapons that ended
void OnlineSession::sendPickupAndTransportReports() {
  std::unique_ptr<World>& world = world_;
  for (const auto& pickup : world->takePickups())  // before the cargo that holds the object
    netC->send(sarac::net::encode(sarac::net::Pickup{pickup.key, int16_t(pickup.item)}),
               sarac::net::Delivery::Reliable);
  for (const auto& report : world->takeTransportReports())  // 0x6B / 0x99 / 0x7A
    netC->send(
        sarac::net::encode(sarac::net::TransportReport{report.kind, report.id, 0, 0, report.value, report.mine}),
        sarac::net::Delivery::Reliable);
  if (!netTransportsAsked) {  // 0x68 FUN_004ad150: the ships in flight for this world
    netTransportsAsked = true;
    netC->send(sarac::net::encode(sarac::net::TransportReport{sarac::TransportReportKind::ListAll, 0, 0, 0, 0, 0}),
               sarac::net::Delivery::Reliable);
  }
  for (const WeaponGone& gone : world->takeWeaponsGone()) {  // original 0x0F (FUN_004ac130)
    sarac::net::WeaponEnded weaponEnded{
        0,
        gone.type,
        gone.id,
        {sarac::net::wrapWorld(gone.pos.x), int32_t(std::lround(gone.pos.y)), sarac::net::wrapWorld(gone.pos.z)}};
    netC->send(sarac::net::encode(weaponEnded), sarac::net::Delivery::Reliable);
  }
}

// the radio goes through the server: the memories (0x16) and the own lines (0x08)
void OnlineSession::syncRadioChannels() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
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
}

// trade with the docked partner: 0x2F..0x34 out (before the cargo report, so the server knows the answer first)
void OnlineSession::syncTrade() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  sarac::Trade& tr = world->trade();
  tr.tick(nowMs());
  for (const auto& tradeMsg : tr.takeOut())
    netC->send(sarac::net::encode(sarac::net::Trade{uint16_t(tr.partner()), uint8_t(tradeMsg.kind),
                                                    uint8_t(tradeMsg.answer), tradeMsg.amount,
                                                    sarac::net::toCargo(0, 0, {tradeMsg.item}).items[0]}),
               sarac::net::Delivery::Reliable);
  // mode 0x4002 (Player_DockRequested / the accepted request): the trade dialog opens; undocked: it closes
  if (tr.isOpen() && !front.tradeScreen() && front.state() == FrontEnd::State::World) {
    FrontEnd::TradeLink link;
    link.trade = &tr;
    if (const sarac::Radio::Person* partner = world->radio().person(tr.partner())) link.partnerName = partner->name;
    link.lines = [&] { return world->tradeLines(); };
    link.say = [&](const std::string& text) { world->tradeSay(text); };
    link.undock = [&] {
      if (world->dockingDevice()) world->toggleDockingDevice(false);
    };
    link.now = hooks_.now;
    front.openTradeAtSea(link);
  } else if (!tr.isOpen() && front.tradeScreen()) {
    front.leaveSeaCargo();
  } else if (front.tradeScreen() && tr.takeChanged()) {
    front.tradeRefresh();
  }
}

// private chat: timer (FUN_0041f010), 0x17 out (FUN_004ac2d0), cockpit messages (FUN_0043a880)
void OnlineSession::syncPrivateChat() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  sarac::PrivateChat& pc = world->privateChat();
  pc.tick(nowMs());
  for (const auto& chatMsg : pc.takeOut())
    netC->send(sarac::net::encode(sarac::net::ChatPrivate{
                   uint16_t(chatMsg.station), uint8_t(chatMsg.kind), uint16_t(chatMsg.room), {}}),
               sarac::net::Delivery::Reliable);
  const auto notice = pc.takeNotice();
  if (!notice.text.empty()) {
    if (notice.ms > 0 && hooks_.showMsg) hooks_.showMsg(notice.text, uint64_t(notice.ms), false);
    else if (front.privateDialogOpen()) front.showOkBox(notice.text);  // FUN_004797e0 over the open dialog
  }
  if (hooks_.cockpitQuestion) hooks_.cockpitQuestion(pc.cockpitQuestion());
  front.radioPrivatePoll();
}

// persons of the radio: the original asks with 0x10 for a new one (FUN_0041c620 -> FUN_004ab6c0) and enters the
// answer 0x11 (bit 1) with FUN_0041c440; here the PlayerInfo of every station is known already (A234)
void OnlineSession::syncRadioPersons() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  std::vector<std::tuple<int, std::string, int, int>> upd;
  for (const auto& person : world->radio().persons()) {
    if (person.id <= 0 || person.id >= Radio::kSavedId) continue;
    auto it = netC->peers().find(uint16_t(person.id));
    if (it == netC->peers().end()) continue;
    if (person.name != it->second.name || person.city != it->second.city || person.rank != it->second.rank)
      upd.emplace_back(person.id, it->second.name, it->second.city, it->second.rank);
  }
  for (const auto& [id, name, city, rank] : upd) world->radioMut().setPersonInfo(id, name, city, rank);
  if (!upd.empty()) front.radioRefresh();
}

// city joined: exit code 3 before the cargo with the new credits; the trades with the city shop
void OnlineSession::sendCityReports() {
  FrontEnd& front = front_;
  for (int city : front.cityJoins)
    if (city >= 1 && city <= 4)
      netC->send(sarac::net::encode(sarac::net::Destroyed{0, sarac::net::CauseJoinCity, uint8_t(city)}),
                 sarac::net::Delivery::Reliable);
  front.cityJoins.clear();
  for (const auto& trade : front.cityTrades) {  // original 0x20 right after the trade, before the cargo report
    sarac::net::CityTrade cityTrade;
    cityTrade.kind = uint8_t(trade.t.kind);
    cityTrade.city = uint8_t(trade.city);
    for (int k = 0; k < 4; ++k) cityTrade.parts[size_t(k)] = trade.t.parts[size_t(k)];
    cityTrade.item = int16_t(trade.t.item);
    cityTrade.slot = int16_t(trade.t.slot);
    cityTrade.ammo = int16_t(trade.t.ammo);
    cityTrade.fill = trade.t.fill;
    cityTrade.amount = trade.t.amount;
    cityTrade.price = trade.t.price;
    cityTrade.outpost = uint8_t(std::clamp(trade.outpost, 0, 12));  // byte 3 bits 4..7
    if (cityTrade.city >= 1 && cityTrade.city <= 6)
      netC->send(sarac::net::encode(cityTrade), sarac::net::Delivery::Reliable);
  }
}

// the refinery actions of the world and of the front end, before the cargo report
void OnlineSession::sendRefineryReports() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  if (world)  // 0x4F / 0x51 / 0x53 (FUN_004acdd0 / FUN_004ace30 / FUN_004acea0), before the cargo report
    for (const auto& refineryMsg : world->takeRefineryNet()) {
      if (refineryMsg.refinery < 0 || refineryMsg.refinery > 255 || refineryMsg.place < 0 || refineryMsg.place > 255)
        continue;
      if (refineryMsg.kind == 3)  // 0x64 / 0x66 (FUN_004ad0f0 / FUN_004ad120)
        netC->send(sarac::net::encode(
                       sarac::net::RefineryRepair{uint8_t(refineryMsg.refinery), uint8_t(refineryMsg.place), 0}),
                   sarac::net::Delivery::Reliable);
      else if (refineryMsg.kind == 2)
        netC->send(
            sarac::net::encode(sarac::net::RefineryDamage{uint8_t(refineryMsg.refinery), uint8_t(refineryMsg.place),
                                                          uint8_t(std::clamp(refineryMsg.damage, 1, 255))}),
            sarac::net::Delivery::Reliable);
      else
        netC->send(
            sarac::net::encode(sarac::net::RefineryBox{uint8_t(refineryMsg.refinery), uint8_t(refineryMsg.place),
                                                       uint8_t(refineryMsg.level), uint8_t(refineryMsg.kind), false}),
            sarac::net::Delivery::Reliable);
    }
  for (const auto& [refinery, change] : front.refineryAccountOut)  // 0x5B FUN_004aced0 (OWNERBOR, FUN_004faa50 0x2E)
    if (refinery >= 0 && refinery < 256)
      netC->send(sarac::net::encode(sarac::net::RefineryAccount{uint8_t(refinery), 0, change}),
                 sarac::net::Delivery::Reliable);
  front.refineryAccountOut.clear();
  for (const auto& [refinery, in] : front.refineryVisits)  // 0x79 FUN_004ad2b0
    if (refinery >= 0 && refinery < 256)
      netC->send(sarac::net::encode(sarac::net::RefineryVisit{uint8_t(refinery), uint8_t(in ? 1 : 0)}),
                 sarac::net::Delivery::Reliable);
  front.refineryVisits.clear();
  for (int refinery : front.stockRequests)  // 0x4C
    if (refinery >= 0 && refinery < 256) {
      sarac::net::RefineryStock refineryStock;
      refineryStock.refinery = uint8_t(refinery);
      refineryStock.request = true;
      netC->send(sarac::net::encode(refineryStock), sarac::net::Delivery::Reliable);
    }
  front.stockRequests.clear();
  for (const auto& [refinery, regulators] : front.regulatorsOut)  // 0x5D FUN_004acf00
    if (refinery >= 0 && refinery < 256) {
      sarac::net::RefineryRegulators refineryRegulators;
      refineryRegulators.refinery = uint8_t(refinery);
      for (int i = 0; i < 4; ++i)
        refineryRegulators.regulators[i] = int16_t(std::clamp(regulators[size_t(i)], -100, 999));
      netC->send(sarac::net::encode(refineryRegulators), sarac::net::Delivery::Reliable);
    }
  front.regulatorsOut.clear();
  for (const auto& goods : front.goodsOut) {  // 0x77 FUN_004ad220 / 0x76 FUN_004ad280
    if (goods.refinery < 0 || goods.refinery >= 256 || goods.op.bay < 0 || goods.op.bay >= 256) continue;
    // the cargo the action starts from
    if (goods.op.before != netCargoLast || goods.op.creditsBefore != netCreditsLast) {
      netC->send(
          sarac::net::encode(sarac::net::toCargo(goods.op.creditsBefore, front.player.shipClass, goods.op.before)),
          sarac::net::Delivery::Reliable);
      netCargoLast = goods.op.before;
      netCreditsLast = goods.op.creditsBefore;
    }
    netC->send(sarac::net::encode(sarac::net::RefineryGoods{
                   uint8_t(goods.refinery), uint8_t(goods.op.op), uint8_t(goods.op.bay),
                   uint8_t(goods.op.all ? 1 : 0), uint16_t(std::max(goods.op.item, 0)), int16_t(goods.op.field)}),
               sarac::net::Delivery::Reliable);
    netCargoLast.clear();  // the result follows with the next cargo report
    netCreditsLast = -1;
  }
  front.goodsOut.clear();
  for (const auto& [refinery, queue] : front.queueOut)  // 0x82 FUN_004ad530
    if (refinery >= 0 && refinery < 256) {
      sarac::net::RefineryQueue refineryQueue;
      refineryQueue.refinery = uint8_t(refinery);
      for (const auto& order : queue) refineryQueue.orders.push_back({order.itemId, order.count, order.mask});
      netC->send(sarac::net::encode(refineryQueue), sarac::net::Delivery::Reliable);
    }
  front.queueOut.clear();
}

// the world's reports (the animals, terrain, effects, launchers, docking, police, outposts): the animals
void OnlineSession::sendAnimalReports(int64_t now, uint16_t me) {
  std::unique_ptr<World>& world = world_;
  for (const auto& animalMsg : world->takeAnimalNet()) {  // 0x12 / 0x14 / 0x95 / 0x13 / 0x35 / 0xBB / 0x37
    using namespace sarac::net;
    const int64_t serverMs = netC->clock().serverTime(now);
    const uint16_t id = uint16_t(std::clamp(animalMsg.animal, 0, 65535));
    using sarac::AnimalAttackKind, sarac::AnimalEventKind, sarac::AnimalNetKind;
    const auto attackKind = [](AnimalNetKind kind) {
      switch (kind) {
        case AnimalNetKind::AttackEnded: return AnimalAttackKind::Ended;
        case AnimalNetKind::AttackSecondary: return AnimalAttackKind::Secondary;
        case AnimalNetKind::ChaseStarted: return AnimalAttackKind::ChaseStarted;
        default: return AnimalAttackKind::Ask;
      }
    };
    if (animalMsg.kind == AnimalNetKind::AttackAsk || animalMsg.kind == AnimalNetKind::AttackEnded ||
        animalMsg.kind == AnimalNetKind::AttackSecondary || animalMsg.kind == AnimalNetKind::ChaseStarted) {
      AnimalAttack attack{attackKind(animalMsg.kind), id, me, serverMs - animalMsg.ageMs};
      // the animal's pose (ask / secondary / started), the collision (end)
      attack.pos[0] = wrapWorld(animalMsg.pos.x);
      attack.pos[1] = int32_t(animalMsg.pos.y);
      attack.pos[2] = wrapWorld(animalMsg.pos.z);
      attack.dir[0] = int16_t(animalMsg.dir.x);
      attack.dir[1] = int16_t(animalMsg.dir.y);
      attack.dir[2] = int16_t(animalMsg.dir.z);
      attack.reason = animalMsg.kind == AnimalNetKind::AttackEnded && animalMsg.value == 1 ? 1 : 0;
      netC->send(encode(attack), Delivery::Reliable);
    } else if (animalMsg.kind == AnimalNetKind::Killed) {
      AnimalKilled animalKilled;
      animalKilled.animal = id;
      animalKilled.station = me;
      animalKilled.time = serverMs;
      animalKilled.pos[0] = wrapWorld(animalMsg.pos.x);
      animalKilled.pos[1] = int32_t(animalMsg.pos.y);
      animalKilled.pos[2] = wrapWorld(animalMsg.pos.z);
      auto row = [](const sarac::Vec3& direction, int16_t packed[3]) {
        packed[0] = int16_t(std::lround(direction.x * 1024));
        packed[1] = int16_t(std::lround(direction.y * 1024));
        packed[2] = int16_t(std::lround(direction.z * 1024));
      };
      row(animalMsg.dir, animalKilled.dir);
      row(animalMsg.up, animalKilled.up);
      animalKilled.shredded = animalMsg.shredded;
      netC->send(encode(animalKilled), Delivery::Reliable);
    } else if (animalMsg.kind == AnimalNetKind::Bleed || animalMsg.kind == AnimalNetKind::Flee ||
               animalMsg.kind == AnimalNetKind::Net) {  // 0x35 / 0xBB / 0x2C
      const AnimalEventKind kind = animalMsg.kind == AnimalNetKind::Bleed ? AnimalEventKind::Bleed
                                   : animalMsg.kind == AnimalNetKind::Net ? AnimalEventKind::Net
                                                                          : AnimalEventKind::Flee;
      netC->send(encode(AnimalEvent{kind, id, me, uint16_t(std::clamp(animalMsg.value, 0, 65535)), serverMs}),
                 Delivery::Reliable);
    } else if (animalMsg.kind == AnimalNetKind::SquareAsk) {
      netC->send(encode(AnimalSquare{id}), Delivery::Reliable);
    }
  }
}

// the terrain asked for, weapon effects, launcher shots and docking flights
void OnlineSession::sendEffectReports(uint16_t me) {
  std::unique_ptr<World>& world = world_;
  if (sarac::Vec3 at; world->takeTerrainAsk(at)) {  // 0x36
    using namespace sarac::net;
    sarac::net::TerrainCellsRequest terrainCellsRequest;
    terrainCellsRequest.pos[0] = wrapWorld(at.x);
    terrainCellsRequest.pos[1] = int32_t(at.y);
    terrainCellsRequest.pos[2] = wrapWorld(at.z);
    netC->send(encode(terrainCellsRequest), Delivery::Reliable);
  }
  for (const auto& effect : world->takeEffectNet())  // 0x81 / 0x8A / 0xB0 (the value is the server's)
    netC->send(encode(sarac::net::WeaponEffect{uint8_t(effect.kind), me, 0}), sarac::net::Delivery::Reliable);
  for (const auto& shot : world->takeLauncherShots()) {  // 0xAE
    sarac::net::LauncherShot launcherShot;
    launcherShot.station = me;
    launcherShot.target = shot.target;
    launcherShot.type = shot.type;
    launcherShot.id = shot.id;
    launcherShot.stealth = shot.stealth;
    launcherShot.pos = {sarac::net::wrapWorld(shot.pos.x), int32_t(shot.pos.y), sarac::net::wrapWorld(shot.pos.z)};
    for (int k = 0; k < 3; ++k) launcherShot.dir[size_t(k)] = int16_t(std::lround((&shot.dir.x)[k] * 1024));
    netC->send(encode(launcherShot), sarac::net::Delivery::Reliable);
  }
  for (const auto& [inst, gate] : world->takeDockNet())  // 0x21
    netC->send(encode(sarac::net::DockFlight{me, uint16_t(inst), uint8_t(gate)}), sarac::net::Delivery::Reliable);
}

// the police boats
void OnlineSession::sendPoliceReports(int64_t now, uint16_t me) {
  std::unique_ptr<World>& world = world_;
  for (const auto& policeMsg : world->takePoliceNet()) {  // 0x27 / 0x9A, 0x2B, 0x29, 0x2A, 0x39, 0x98
    using namespace sarac::net;
    const uint8_t cityByte = uint8_t(policeMsg.city), boatByte = uint8_t(policeMsg.boat);
    if (policeMsg.kind == 0) {
      netC->send(encode(PoliceRequest{cityByte, uint8_t(policeMsg.mask)}), Delivery::Reliable);
    } else if (policeMsg.kind == 1) {
      netC->send(encode(PoliceLeave{cityByte, boatByte}), Delivery::Reliable);
    } else if (policeMsg.kind <= 3) {
      PoliceBoatState policeBoatState;
      policeBoatState.kind = uint8_t(policeMsg.kind == 2 ? 1 : 2);
      policeBoatState.city = cityByte;
      policeBoatState.boat = boatByte;
      policeBoatState.state = uint8_t(policeMsg.kind == 2 ? 2 : 3);
      policeBoatState.target = me;
      policeBoatState.pos[0] = wrapWorld(policeMsg.pos.x);
      policeBoatState.pos[1] = int32_t(policeMsg.pos.y);
      policeBoatState.pos[2] = wrapWorld(policeMsg.pos.z);
      policeBoatState.dir[0] = int16_t(std::lround(policeMsg.dir.x * 1024));
      policeBoatState.dir[1] = int16_t(std::lround(policeMsg.dir.y * 1024));
      policeBoatState.dir[2] = int16_t(std::lround(policeMsg.dir.z * 1024));
      policeBoatState.time = netC->clock().serverTime(now);
      netC->send(encode(policeBoatState), Delivery::Reliable);
    } else {
      netC->send(encode(PoliceDamage{cityByte, boatByte, uint8_t(std::clamp(policeMsg.damage, 0, 255)),
                                     policeMsg.kind == 5, uint8_t(policeMsg.band), policeMsg.mineId}),
                 Delivery::Reliable);
    }
  }
}

// outpost boxes and their damage
void OnlineSession::sendOutpostReports() {
  std::unique_ptr<World>& world = world_;
  for (const auto& outpostMsg : world->takeOutpostNet()) {  // 0x42 / 0x44 / 0x46
    if (outpostMsg.kind == 2) {
      netC->send(
          sarac::net::encode(sarac::net::OutpostDamage{uint8_t(outpostMsg.outpost), uint8_t(outpostMsg.platform),
                                                       uint8_t(std::clamp(outpostMsg.damage, 0, 255)), false, 0}),
          sarac::net::Delivery::Reliable);
      continue;
    }
    sarac::net::OutpostBox outpostBox;
    outpostBox.outpost = uint8_t(outpostMsg.outpost);
    outpostBox.platform = uint8_t(outpostMsg.platform);
    outpostBox.city = uint8_t(outpostMsg.city);
    outpostBox.stage = uint8_t(outpostMsg.kind);
    outpostBox.damage = uint8_t(std::clamp(outpostMsg.damage, 0, 255));
    outpostBox.pos = {int32_t(outpostMsg.pos.x), int32_t(outpostMsg.pos.y), int32_t(outpostMsg.pos.z)};
    outpostBox.dir = {int16_t(outpostMsg.dir[0]), int16_t(outpostMsg.dir[1]), int16_t(outpostMsg.dir[2])};
    netC->send(sarac::net::encode(outpostBox), sarac::net::Delivery::Reliable);
  }
}

// upgrade prices, cameras, licences, purchases and money transfers
void OnlineSession::sendPurchaseReports() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  for (const auto& [refinery, prices] : front.upgradePricesOut)  // 0x83 FUN_004ad600
    if (refinery >= 0 && refinery < 256) {
      sarac::net::RefineryUpgradePrices refineryUpgradePrices;
      refineryUpgradePrices.refinery = uint8_t(refinery);
      for (int i = 0; i < 6; ++i)
        refineryUpgradePrices.prices[size_t(i)] = std::clamp(prices[size_t(i)], 0, sarac::net::kMaxUpgradePrice);
      netC->send(sarac::net::encode(refineryUpgradePrices), sarac::net::Delivery::Reliable);
    }
  front.upgradePricesOut.clear();
  if (world)
    for (const auto& [set, cam] : world->takeCameraNet()) {  // 0x9C / 0x9D
      sarac::net::Camera camera;
      camera.kind = set ? 0 : 1;
      camera.cameras = {sarac::net::toCameraEntry(cam)};
      netC->send(sarac::net::encode(camera), sarac::net::Delivery::Reliable);
    }
  for (const auto& [bits, city] : front.licenceOut)  // 0x88 with the city
    netC->send(sarac::net::encode(sarac::net::UpgradeLicence{uint8_t(bits & 0x3F), uint8_t(std::clamp(city, 0, 6))}),
               sarac::net::Delivery::Reliable);
  front.licenceOut.clear();
  for (const auto& purchase : front.purchaseOut) {  // the state before the purchase, then the purchase
    if (purchase.items != netCargoLast || purchase.ship != netShipLast || purchase.credits != netCreditsLast ||
        purchase.shipClass != netClassLast) {
      auto cs = sarac::net::toCargo(purchase.credits, purchase.shipClass, purchase.items, purchase.ship);
      cs.hitsApplied = netHitsApplied;
      netHitsSent = netHitsApplied;
      netC->send(sarac::net::encode(cs), sarac::net::Delivery::Reliable);
      netCargoLast = purchase.items;
      netShipLast = purchase.ship;
      netCreditsLast = purchase.credits;
      netClassLast = purchase.shipClass;
    }
    netC->send(
        sarac::net::encode(sarac::net::Purchase{uint8_t(purchase.kind), uint8_t(std::clamp(purchase.city, 0, 6)),
                                                int16_t(purchase.slot), purchase.level, purchase.x, purchase.z}),
        sarac::net::Delivery::Reliable);
  }
  front.purchaseOut.clear();
  for (const auto& [amount, name] : front.transferOut)  // 0x25 kind 1 FUN_004ac6e0
    netC->send(sarac::net::encode(sarac::net::MoneyTransfer{0, amount, name.substr(0, 32)}),
               sarac::net::Delivery::Reliable);
  front.transferOut.clear();
}

// transport calls, owner actions and the refinery mailbox
void OnlineSession::sendRefineryOwnerReports() {
  FrontEnd& front = front_;
  for (const auto& [refinery, city] : front.transportCalls)  // 0x6D FUN_004ad1a0
    if (refinery >= 0 && refinery < 256 && city >= 1 && city <= 4)
      netC->send(sarac::net::encode(sarac::net::TransportReport{sarac::TransportReportKind::Call, 0,
                                                                uint8_t(refinery), uint8_t(city), 0, 0}),
                 sarac::net::Delivery::Reliable);
  front.transportCalls.clear();
  for (const auto& action : front.refineryActions)  // 0x80 FUN_004ad4e0 / 0x7D FUN_004ad4b0
    if (action.refinery >= 0 && action.refinery < 256)
      netC->send(sarac::net::encode(sarac::net::RefineryOwnerAction{uint8_t(action.refinery), uint8_t(action.action),
                                                                    uint8_t(action.value ? 1 : 0)}),
                 sarac::net::Delivery::Reliable);
  front.refineryActions.clear();
  for (int refinery : front.mailboxRequests)  // 0x62 FUN_004ad0b0
    if (refinery >= 0 && refinery < 256) {
      sarac::net::RefineryMailbox refineryMailbox;
      refineryMailbox.refinery = uint8_t(refinery);
      refineryMailbox.request = true;
      netC->send(sarac::net::encode(refineryMailbox), sarac::net::Delivery::Reliable);
    }
  front.mailboxRequests.clear();
  for (const auto& [refinery, text] : front.mailboxPosts)  // 0x61 FUN_004ad060
    if (refinery >= 0 && refinery < 256)
      netC->send(sarac::net::encode(sarac::net::RefineryPost{uint8_t(refinery), text.substr(0, 255)}),
                 sarac::net::Delivery::Reliable);
  front.mailboxPosts.clear();
  for (const auto& rep : front.mailboxReports)  // 0x97 FUN_004adb20 + 0x96 FUN_004adac0
    if (rep.refinery >= 0 && rep.refinery < 256)
      netC->send(sarac::net::encode(sarac::net::RefineryReport{uint8_t(rep.refinery), rep.subject.substr(0, 64), rep.times}),
                 sarac::net::Delivery::Reliable);
  front.mailboxReports.clear();
}

// points events and salary requests
void OnlineSession::sendScoreAndSalaryReports() {
  FrontEnd& front = front_;
  for (const auto& event : netScoreEvents) netC->send(sarac::net::encode(event), sarac::net::Delivery::Reliable);
  netScoreEvents.clear();
  for (uint32_t hours : front.salaryRequests)  // original 0x92 FUN_004ad900 (Salary_Pay FUN_004c4590)
    if (hours > 0) netC->send(sarac::net::encode(sarac::net::SalaryRequest{hours}), sarac::net::Delivery::Reliable);
}

// the front end and the world learn whether the game is online; online the points go to the server
void OnlineSession::syncOnlineFlags() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  using sarac::net::Client;
  front.cityTrades.clear();
  front.salaryRequests.clear();
  front.online = netC->state() == Client::State::Online;
  if (world && world->netRefineries() != front.online) world->setNetRefineries(front.online);
  if (world && world->netDepth() != front.online) world->setNetDepth(front.online);
  if (front.online && !sarac::pointsSink())
    sarac::pointsSink() = [this](int event, int index, bool x) {  // FUN_004ad8c0 (0x90) instead of the own sum
      netScoreEvents.push_back(sarac::net::ScoreEvent{uint8_t(event), x, uint16_t(std::clamp(index, 0, 0xFFFF))});
    };
  else if (!front.online && sarac::pointsSink())
    sarac::pointsSink() = nullptr;
}

// the own inventory, ship and credits when they changed (at most every 250 ms)
void OnlineSession::sendCargoReport(int64_t now) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  using sarac::net::Client;
  if (netC->state() == Client::State::Online && netCargoReady && now - netCargoSentMs >= 250) {
    // own changes go to the server (original Net_SendCargoSpace FUN_004ac4d0 at the city / exit points)
    sarac::inv::Items items = sarac::inv::itemsOf(front.player);
    sarac::inv::Ship ship = sarac::inv::shipOf(front.player);
    if (items != netCargoLast || ship != netShipLast || front.player.credits != netCreditsLast ||
        front.player.shipClass != netClassLast || netHitsApplied != netHitsSent) {
      if (world)
        for (const auto& pickup : world->takePickups())
          netC->send(sarac::net::encode(sarac::net::Pickup{pickup.key, int16_t(pickup.item)}),
                     sarac::net::Delivery::Reliable);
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
}

// offline or off the sea: no own state, no proxies and weapon copies, the queues of the sea emptied
void OnlineSession::leaveSea() {
  std::unique_ptr<World>& world = world_;
  using sarac::net::Client;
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
}

// the own state for the next report, a jump marked as such, with the police boats that escort the SARAC
RemoteReport OnlineSession::reportOwnState(int64_t now) {
  std::unique_ptr<World>& world = world_;
  RemoteReport own = world->ownReport();
  // a jump (teleporter, dock exit, respawn) is reported as such; the server accepts it without the speed check (A208)
  const Vec3 moved = own.pos - netLastPos;
  if (netPlaced || (netHasLast && std::sqrt(moved.x * moved.x + moved.y * moved.y + moved.z * moved.z) >
                                      5000.0f * float(now - netLastMs) / 1000.0f + 2000.0f))
    own.teleported = true;
  netPlaced = false;
  netLastPos = own.pos;
  netLastMs = now;
  netHasLast = true;
  {
    sarac::net::SubState ss = sarac::net::toSubState(own);
    const int64_t serverMs = netC->clock().serverTime(now);
    for (const auto& escort : world->policeEscorts()) {  // stepInfo 0x40 (FUN_00470ba0)
      sarac::net::PoliceEscort pe;
      pe.city = uint8_t(escort.city);
      pe.boat = uint8_t(escort.boat);
      pe.pos[0] = sarac::net::wrapWorld(escort.pos.x);
      pe.pos[1] = int32_t(escort.pos.y);
      pe.pos[2] = sarac::net::wrapWorld(escort.pos.z);
      pe.dir[0] = int16_t(std::lround(escort.dir.x * 1024));
      pe.dir[1] = int16_t(std::lround(escort.dir.y * 1024));
      pe.dir[2] = int16_t(std::lround(escort.dir.z * 1024));
      pe.time = serverMs;
      ss.escorts.push_back(pe);
    }
    netC->setOwnState(ss);
  }
  return own;
}

// the server's correction, the other SARACs and their weapon copies and escorts, the owners that left
void OnlineSession::updateRemotes(int64_t now, const RemoteReport& own) {
  std::unique_ptr<World>& world = world_;
  if (auto correction = netC->takeCorrection())  // the server has the last word: back to the last accepted state
    world->setSubWorldPose(float(correction->pos[0]), float(correction->pos[1]), float(correction->pos[2]),
                           sarac::net::unpackAngle(correction->yaw));
  netC->pruneOthers(now);
  const int64_t netNow = netC->clock().serverTime(now);
  for (const auto& [st, other] : netC->others()) remotes.report(sarac::net::toReport(st, other.state), netNow);
  // FUN_00526660: each 20 ms step corrected by the ground / ceiling where the previous one left the proxy (A209)
  for (const World::ProxyLift& lift : world->takeProxyLifts()) remotes.lift(lift.station, float(lift.dy));  // A223
  remotes.update(netNow, RemoteSubs::kDropMs, [&](const sarac::RemoteReport& report, const sarac::Vec3& pos) {
    return world->remoteGroundStep(report.shipClass, report.yaw, report.pitch, report.roll, pos);
  });
  std::vector<RemoteSubs::View> views = remotes.views();
  for (auto& view : views) {
    view.pos = sarac::net::nearestImage(view.pos, own.pos);
    if (auto peer = netC->peers().find(view.station); peer != netC->peers().end())
      sarac::setProxyInfo(view, peer->second.name, peer->second.city, peer->second.rank, peer->second.cityFlags,
                          peer->second.beaconFlags);
  }
  world->setRemoteSubs(views);
  world->setOwnStation(netC->welcome().station);
  std::vector<World::RemoteWeapons> weapons;  // stepInfo copies of the stations still reporting
  for (const auto& [st, other] : netC->others()) {
    World::RemoteWeapons stationWeapons{
        st, other.state.netTime, int(std::clamp<int64_t>(netNow - other.state.netTime, 0, 3000)), {}, {}};
    for (const auto& weapon : other.state.weapons) {
      WeaponStep step = sarac::net::toStep(weapon);
      step.pos = sarac::net::nearestImage(step.pos, own.pos);
      stationWeapons.steps.push_back(step);
    }
    // entry 0xFF: hangs at the owner, no position
    stationWeapons.kingpin = sarac::net::toReport(st, other.state).kingpin;
    weapons.push_back(std::move(stationWeapons));
    for (const auto& escort : other.state.escorts) {  // stepInfo 0x40 -> FUN_00470b50
      const sarac::Vec3 pos =
          sarac::net::nearestImage({float(escort.pos[0]), float(escort.pos[1]), float(escort.pos[2])}, own.pos);
      world->policeEscort(st, escort.city, escort.boat, pos,
                          {escort.dir[0] / 1024.0f, escort.dir[1] / 1024.0f, escort.dir[2] / 1024.0f},
                          int(std::clamp<int64_t>(netNow - escort.time, 0, 600000)));
    }
  }
  world->syncRemoteWeapons(weapons);
  // A215: 0x01 for a station that left the game (PlayerInfo without a name): its copies end, the torpedo
  // copies with their explosion (FUN_004a33c0); a station only out of sight keeps its copies flying
  std::vector<uint16_t> left;
  for (const auto& copy : world->weaponCopies())
    if (!netC->peers().count(copy.station) && std::find(left.begin(), left.end(), copy.station) == left.end())
      left.push_back(copy.station);
  for (uint16_t st : left) world->ownerLeft(st);
}

// the password typed into NET_ENT.DLG goes to the login (A303), with a new one for F3 (A310)
void OnlineSession::takeEnteredPassword() {
  FrontEnd& front = front_;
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
}

// the connection changed its state: the steps of NET_ENT.DLG, the login notes, NET_EX.DLG when it broke while
// playing (A308), a line for the console
void OnlineSession::followConnectionState() {
  FrontEnd& front = front_;
  using sarac::net::Client;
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
    // a version answer that names the server's version is said in the note below (A306), not as the raw text
    const bool versionKnown = why == R::Version && sarac::net::parseVersionReject(netC->rejection().text);
    front.netProgress(Step::LoginFailed, versionKnown ? std::string() : netC->rejection().text);
    if (why == R::Version) front.setLoginNote(versionNote(netC->rejection().text));  // A306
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
  // A308: the connection broke while playing (VCNSERVCMD_FATALLOSTCONNECTION -> Net_StatusScreen): NET_EX.DLG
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

// start the game the server plays once its start information is complete, and the own counters from the record
void OnlineSession::enterServerGame() {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  using sarac::net::Client;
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
}

// the prices of the city the SARAC is in, or of the outpost / refinery it waits at (0x1E): on entering a city
// (City_DepartmentHandler 0xD with reset) and every 30 s while +0x3C1 is set (FUN_004426e0 -> FUN_004aeb50)
void OnlineSession::askCityPrices(int64_t now, bool atSea) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  int sel = front.currentCitySel();
  // A245: docked at an outpost / a refinery while the table is not valid, the department waits for it
  // (FUN_00477430 / FUN_00477610 / FUN_0047a280 / FUN_004789a0 poll *DAT_00642824 each frame); **assumption**:
  // OpenSARAC asks for the prices of Player_CurrentCity (FUN_004bff40: outpost owner, at sea +0x3CE) meanwhile,
  // as FUN_004cb180 / FUN_004f4cc0 do (FUN_004aeb50(0, -1)), so the wait cannot last
  if (sel == 0 && atSea && !sarac::economy().valid) {
    if (const int outpost = world->dockableOutpost(); outpost >= 0) sel = world->outpostOwner(outpost);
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

// the game messages of the server: every kind goes to one of the handlers below
void OnlineSession::handleInbox(int64_t now, bool atSea) {
  std::unique_ptr<World>& world = world_;
  for (const auto& msg : netC->takeInbox()) {
    const auto type = sarac::net::peekType(msg);
    if (!type) continue;
    if (handleAccountMessage(*type, msg) || handleRefineryMessage(*type, msg) || handleSeaObjectMessage(*type, msg, now))
      continue;
    if (!world) continue;
    if (!handleCombatMessage(*type, msg, atSea)) handleChatMessage(*type, msg);
  }
}

// prices, wars, money, missions, the city members and the inventory; false: not one of these
bool OnlineSession::handleAccountMessage(net::MsgType type, const std::vector<uint8_t>& msg) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  if (type == sarac::net::MsgType::CityPrices) {  // 0x1F -> FUN_004a45a0: table, refresh when changed
    if (auto cityPrices = sarac::net::decodeCityPrices(msg);
        cityPrices && sarac::setEconomy(cityPrices->city, cityPrices->buy, cityPrices->sell))
      front.pricesChanged();
    return true;
  }
  if (type == sarac::net::MsgType::WarFlags) {  // 0x26 -> FUN_004a4b80
    if (auto warFlags = sarac::net::decodeWarFlags(msg); warFlags && world) {
      world->applyWarFlags(warFlags->war, netWarsKnown);
      netWarsKnown = true;
    }
    return true;
  }
  if (type == sarac::net::MsgType::MoneyTransfer) {  // 0x25 kind 1 FUN_004a49a0 / 0x24 FUN_004efb10
    if (auto moneyTransfer = sarac::net::decodeMoneyTransfer(msg))
      front.transferResult(moneyTransfer->result, moneyTransfer->amount, moneyTransfer->name);
    return true;
  }
  if (type == sarac::net::MsgType::Camera) {  // 0x9E at the login
    if (auto camera = sarac::net::decodeCamera(msg); camera && camera->kind == 2) {
      front.player.cameras.clear();  // online the server's list (A257)
      for (const auto& entry : camera->cameras) front.player.cameras.push_back(sarac::net::fromCameraEntry(entry));
    }
    return true;
  }
  if (type == sarac::net::MsgType::UpgradeLicence) {  // 0x88 / login data -> FUN_00516560
    if (auto upgradeLicence = sarac::net::decodeUpgradeLicence(msg)) front.setLicences(upgradeLicence->bits);
    return true;
  }
  if (type == sarac::net::MsgType::Score) {  // 0x91: the server's score (Player +0x3C4)
    if (auto score = sarac::net::decodeScore(msg)) front.player.points = score->score;
    return true;
  }
  if (type == sarac::net::MsgType::Money) {  // 0x25 FUN_004a49a0 / 0xA5 FUN_004a8e70
    if (auto money = sarac::net::decodeMoney(msg)) {
      front.moneyReceived(money->source, money->kind, money->amount, money->time, money->name);
      // FUN_004a49a0 case 5: at sea (DAT_005dbd44 == 0) the salary box 669/670 for 3000 ms (FUN_0043a880)
      if (money->source == 0x25 && money->kind == 5 && world && front.state() == sarac::FrontEnd::State::World)
        world->showNetMessage(front.catalog().text(669) + "\n" + front.catalog().text(670));
    }
    return true;
  }
  if (type == sarac::net::MsgType::CityMission) {  // 0x72 FUN_004a7ae0 / 0x74 FUN_004a7b50
    if (auto cityMission = sarac::net::decodeCityMission(msg)) {
      if (cityMission->done) sarac::removeMission(cityMission->city, cityMission->item);
      else sarac::setMission({cityMission->city, cityMission->item, cityMission->price, cityMission->amount});
      if (world) world->radioMut().refreshNews();  // Radio_RefreshNews FUN_0041f9f0: text 259 of the city news
    }
    return true;
  }
  if (type == sarac::net::MsgType::CityInfo) {  // original 0x0E -> FUN_004a80e0 (city +0x160 / +0x164)
    if (auto cityInfo = sarac::net::decodeCityInfo(msg))
      for (int k = 1; k <= 4; ++k) front.cityMembers[k] = cityInfo->members[k];
    return true;
  }
  if (type == sarac::net::MsgType::CargoState) {  // original 0x04 -> FUN_004a47e0
    if (auto cargoState = sarac::net::decodeCargoState(msg)) {
      if (int(cargoState->shipClass) != front.player.shipClass) {
        front.player.shipClass = cargoState->shipClass;
        front.loadShip();
      }
      const sarac::inv::Items items = sarac::net::fromCargo(*cargoState);
      if (sarac::inv::apply(front.player, front.catalog(), items)) {
        front.player.credits = cargoState->credits;
        // the server's ship parts (none known yet: the own ones are reported with the next change)
        if (cargoState->hasShip &&
            !sarac::inv::applyShip(front.player, front.catalog(), sarac::net::fromShipEntries(cargoState->ship)))
          std::fprintf(stderr, "net: server ship parts do not fit the ship\n");
        netShipLast = cargoState->hasShip ? sarac::inv::shipOf(front.player) : sarac::inv::Ship{};
        netCargoLast = sarac::inv::itemsOf(front.player);
        netCreditsLast = front.player.credits;
        netClassLast = front.player.shipClass;
        netCargoReady = true;
      } else {
        std::fprintf(stderr, "net: server inventory does not fit the cargo space\n");
      }
    }
    return true;
  }
  return false;
}

// refineries, their towers and transport ships; false: not one of these
bool OnlineSession::handleRefineryMessage(net::MsgType type, const std::vector<uint8_t>& msg) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  const uint16_t me = netC->welcome().station;
  if (type == sarac::net::MsgType::RefineryState) {  // 0x4B / 0x54 -> FUN_004a62d0 / FUN_004a6ab0
    if (auto refineryState = sarac::net::decodeRefineryState(msg); refineryState && world) {
      std::vector<sarac::World::NetPlace> pl;
      for (const auto& place : refineryState->places)
        pl.push_back({place.level, int(place.damage), (long long)place.ageS});
      world->applyRefinery(refineryState->refinery, refineryState->owner, refineryState->city, refineryState->name,
                           pl, refineryState->account, refineryState->autoTransport != 0);
      world->setRefineryName(refineryState->refinery, refineryState->refName);  // 0x7C (FUN_004a8070 -> FUN_00517b50)
      if (refineryState->owner == 3) front.refinerySold(refineryState->refinery);  // 0x4E after the own 0x80
      if (front.state() == FrontEnd::State::Refinery && front.refinery.index == refineryState->refinery)
        front.refreshRefinery();
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefineryAccount) {  // 0x5B -> FUN_004a7280 / 0x5C -> FUN_004a72f0
    if (auto refineryAccount = sarac::net::decodeRefineryAccount(msg))
      front.refineryAccountAnswer(refineryAccount->refinery, refineryAccount->kind == 1, refineryAccount->amount);
    return true;
  }
  if (type == sarac::net::MsgType::RefineryStock) {  // 0x4D / 0x48
    if (auto refineryStock = sarac::net::decodeRefineryStock(msg); refineryStock && !refineryStock->request) {
      front.stockReceived(refineryStock->refinery,
                          {refineryStock->regulators[0], refineryStock->regulators[1], refineryStock->regulators[2],
                           refineryStock->regulators[3]},
                          refineryStock->goods);
      auto orders = [](const std::vector<sarac::net::FactoryEntry>& entries) {
        std::vector<sarac::RefineryOrder> orderList;
        for (const auto& entry : entries) orderList.push_back({entry.item, entry.count, entry.mask});
        return orderList;
      };
      front.factoryReceived(
          refineryStock->refinery, refineryStock->autoProduction != 0,
          {refineryStock->points[0], refineryStock->points[1], refineryStock->points[2], refineryStock->points[3]},
          orders(refineryStock->queue), orders(refineryStock->produced));
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefinerySellInfo) {  // 0x5E
    if (auto refinerySellInfo = sarac::net::decodeRefinerySellInfo(msg)) {
      front.sellInfoReceived(refinerySellInfo->refinery, refinerySellInfo->cityOwned != 0, refinerySellInfo->account,
                             refinerySellInfo->total,
                             {refinerySellInfo->regulators[0], refinerySellInfo->regulators[1],
                              refinerySellInfo->regulators[2], refinerySellInfo->regulators[3]});
      std::vector<sarac::RefineryOrder> pieces;
      for (const auto& entry : refinerySellInfo->produced) pieces.push_back({entry.item, entry.count, entry.mask});
      front.foreignProducedReceived(refinerySellInfo->refinery, pieces);
    }
    return true;
  }
  if (type == sarac::net::MsgType::TowerFire) {  // 0x5F -> FUN_004a7340 (A261)
    if (auto towerFire = sarac::net::decodeTowerFire(msg); towerFire && world && towerFire->target == me)
      world->towerFire(towerFire->refinery, towerFire->place, towerFire->upgrades);
    return true;
  }
  if (type == sarac::net::MsgType::TowerKill) {  // 0x8D -> FUN_004a8890: kills + 1
    if (auto towerKill = sarac::net::decodeTowerKill(msg); towerKill && world) world->towerKilledPlayer();
    return true;
  }
  if (type == sarac::net::MsgType::RefineryUpgradePrices) {  // 0x83 -> FUN_004a82e0
    if (auto refineryUpgradePrices = sarac::net::decodeRefineryUpgradePrices(msg)) {
      const bool own = world && refineryUpgradePrices->refinery < world->refineries().refineries.size() &&
                       world->refineries().refineries[refineryUpgradePrices->refinery].state == 1;
      std::array<int, 6> prices{};
      for (int i = 0; i < 6; ++i) prices[size_t(i)] = refineryUpgradePrices->prices[size_t(i)];
      front.upgradePricesReceived(refineryUpgradePrices->refinery, prices, own);
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefineryName) {  // 0xA3 -> FUN_004a8e30 -> camera dialog event 0x17
    if (auto refineryName = sarac::net::decodeRefineryName(msg);
        refineryName && world && netCamName.first == refineryName->refinery) {
      // FUN_004d7b30 0x17 param 0: the camera is made (the name came with RefineryState)
      if (refineryName->result == 0) {
        world->addCamera(netCamName.second);
      } else if (refineryName->result == 1) {  // FUN_004d96e0: the name is taken
        char line[160];
        std::snprintf(line, sizeof line, front.catalog().text(389).c_str(), netCamName.second.c_str());
        world->showNetMessage(line);
      } else {  // not the owner: DLG_G_OK with text 625
        world->showNetMessage(front.catalog().text(625));
      }
      front.setCameras(front.player.cameras);
      netCamName = {-1, {}};
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefineryMailbox) {  // 0x63 -> FUN_004a7500
    if (auto refineryMailbox = sarac::net::decodeRefineryMailbox(msg); refineryMailbox && !refineryMailbox->request) {
      std::vector<FrontEnd::MailLine> lines;
      for (const auto& line : refineryMailbox->lines) lines.push_back({line.time, line.name, line.text});
      front.mailboxReceived(refineryMailbox->refinery, lines);
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefineryAlarm) {  // 0x8E -> FUN_004a88a0
    if (auto refineryAlarm = sarac::net::decodeRefineryAlarm(msg); refineryAlarm && world)
      world->refineryAttacked(refineryAlarm->refinery);
    return true;
  }
  if (type == sarac::net::MsgType::RefineryRepair) return true;  // 0x64 echo / 0x65 / 0x67: the state follows
  if (type == sarac::net::MsgType::TransportInfo) {  // 0x6A / 0x69 / 0x6E / 0x9F / 0x6C / 0x78
    auto transportInfo = sarac::net::decodeTransportInfo(msg);
    if (!transportInfo || !world) return true;
    using sarac::TransportInfoKind;
    // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960
    if (transportInfo->kind == TransportInfoKind::Started || transportInfo->kind == TransportInfoKind::Listed) {
      const bool fresh = world->startTransportNet(transportInfo->id, transportInfo->refinery, transportInfo->city,
                                                  transportInfo->ageMs, (transportInfo->flags & 0x40) != 0);
      const auto& refs = world->refineries().refineries;
      if (fresh && transportInfo->kind == TransportInfoKind::Started && transportInfo->refinery < refs.size()) {
        const sarac::Refinery& rf = refs[transportInfo->refinery];
        auto fmt = [](std::string format, const std::string& arg) {
          if (const auto at = format.find("%s"); at != std::string::npos) format.replace(at, 2, arg);
          return format;
        };
        // text 390 (map square) to the players of the target city or of the refinery's city (Refinery_OwnerCity
        // FUN_00517520: own -> Player +0x3C1, other player / city -> +0x5C; asm 0x4a7727..0x4a7740)
        const int refCity = rf.state == 1 ? front.homeCity : rf.state == 2 || rf.state == 3 ? rf.ownerCity : -1;
        if (transportInfo->city == front.homeCity || refCity == front.homeCity) {
          const std::string sq = world->mapSquare(float(rf.x), float(rf.z));
          char buf[256];
          std::snprintf(buf, sizeof buf, front.catalog().text(390).c_str(),
                        world->cityNameBySel(transportInfo->city).c_str(), sq.size() > 0 ? sq[0] : ' ',
                        sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
          world->showNetMessage(buf);
        }
        // the owner's automatic transport: texts 342 / 343 for 5000 ms (afterwards)
        if ((transportInfo->flags & 0x60) == 0x60)
          world->showNetMessage(fmt(front.catalog().text(342), world->cityNameBySel(transportInfo->city)) + " " +
                                fmt(front.catalog().text(343), rf.name));
      }
    } else if (transportInfo->kind == TransportInfoKind::WayTimeWanted) {
      // 0x6E FUN_004a79f0 -> FUN_00552bd0: the way time back (0x6F)
      if (const int wayMs = world->transportWayMs(transportInfo->id); wayMs > 0)
        netC->send(sarac::net::encode(sarac::net::TransportReport{sarac::TransportReportKind::WayTime,
                                                                  transportInfo->id, 0, 0, wayMs, 0}),
                   sarac::net::Delivery::Reliable);
    } else if (transportInfo->kind == TransportInfoKind::Attacked) {
      world->transportAttacked(transportInfo->id);
    } else {  // Destroyed, DestroyedByReceiver
      world->transportDestroyedNet(transportInfo->id, transportInfo->goods);
    }
    return true;
  }
  if (type == sarac::net::MsgType::RefineryBox) {  // 0x50 / 0x52 -> FUN_004a6770 / FUN_004a6a10
    if (auto refineryBox = sarac::net::decodeRefineryBox(msg); refineryBox && refineryBox->refused && world)
      world->refineryBoxRefused(refineryBox->refinery, refineryBox->place, refineryBox->level);
    return true;
  }
  return false;
}

// animals, seabed objects, weapon effects, city gates, docking flights, police boats and outposts; false: not one
// of these
bool OnlineSession::handleSeaObjectMessage(net::MsgType type, const std::vector<uint8_t>& msg, int64_t now) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  const uint16_t me = netC->welcome().station;
  // A264: animals
  if (type == sarac::net::MsgType::AnimalAttack) {  // 0x12 / 0x22 / 0x14 / 0x95
    if (auto animalAttack = sarac::net::decodeAnimalAttack(msg); animalAttack && world)
      world->applyAnimalAttack(
          animalAttack->kind, animalAttack->animal, animalAttack->station,
          int(std::clamp<int64_t>(netC->clock().serverTime(now) - animalAttack->time, 0, 600000)));
    return true;
  }
  if (type == sarac::net::MsgType::AnimalKilled) {  // 0x13 -> FUN_004a4180
    if (auto animalKilled = sarac::net::decodeAnimalKilled(msg); animalKilled && world && animalKilled->station != me)
      world->applyAnimalKilled(
          animalKilled->animal, animalKilled->shredded,
          int(std::clamp<int64_t>(netC->clock().serverTime(now) - animalKilled->time, 0, 600000)));
    return true;
  }
  if (type == sarac::net::MsgType::AnimalEvent) {  // 0x35 / 0x2C / 0xBB
    if (auto animalEvent = sarac::net::decodeAnimalEvent(msg); animalEvent && world)
      world->applyAnimalEvent(animalEvent->kind, animalEvent->animal, animalEvent->station, animalEvent->value,
                              int(std::clamp<int64_t>(netC->clock().serverTime(now) - animalEvent->time, 0, 600000)));
    return true;
  }
  if (type == sarac::net::MsgType::AnimalSquareInfo) {  // 0x38 -> FUN_004a5a50
    if (auto animalSquareInfo = sarac::net::decodeAnimalSquareInfo(msg); animalSquareInfo && world)
      world->applyAnimalSquare(animalSquareInfo->first, animalSquareInfo->ages.data(),
                               int(animalSquareInfo->ages.size()));
    return true;
  }
  // A265: seabed objects of others, weapon effects, docking flights
  if (type == sarac::net::MsgType::TerrainCells) {  // 0x19 (and one just taken, A265)
    if (auto terrainCells = sarac::net::decodeTerrainCells(msg); terrainCells && world)
      world->applyTerrainCells(terrainCells->area, terrainCells->cx, terrainCells->cz, terrainCells->radius,
                               std::vector<long long>(terrainCells->keys.begin(), terrainCells->keys.end()));
    return true;
  }
  if (type == sarac::net::MsgType::WeaponEffect) {  // 0x81 / 0x8A / 0xB0
    if (auto weaponEffect = sarac::net::decodeWeaponEffect(msg); weaponEffect && world)
      world->applyWeaponEffect(weaponEffect->kind, weaponEffect->station, weaponEffect->value);
    return true;
  }
  if (type == sarac::net::MsgType::Deposit) {  // 0x18 +1 / 0x19
    if (auto deposit = sarac::net::decodeDeposit(msg); deposit && world)
      world->applyDeposit(
          deposit->kind, deposit->id, deposit->item,
          sarac::net::nearestImage({float(deposit->pos[0]), float(deposit->pos[1]), float(deposit->pos[2])},
                                   world->ownReport().pos),
          deposit->points, deposit->home);
    return true;
  }
  if (type == sarac::net::MsgType::LauncherShot) {  // 0xAE
    if (auto launcherShot = sarac::net::decodeLauncherShot(msg); launcherShot && world)
      world->launcherShotFrom(launcherShot->station, launcherShot->type, launcherShot->id,
                              launcherShot->target == netC->welcome().station, launcherShot->stealth);
    return true;
  }
  if (type == sarac::net::MsgType::CitySaracs) {  // 0x3E / 0x3F
    if (auto citySaracs = sarac::net::decodeCitySaracs(msg);
        citySaracs && world && cityLeave.waiting && citySaracs->city == cityLeave.sel) {
      for (const auto& pos : citySaracs->pos)
        cityLeave.saracs.push_back(
            sarac::net::nearestImage({float(pos[0]), float(pos[1]), float(pos[2])}, world->sub().pos));
      if (citySaracs->last) {  // FUN_004a5b10: count checked, FUN_004c0e10 picks the gate
        // A307: the server's choice (the same rule); without one or for an unknown gate the client draws itself
        if (citySaracs->inst != sarac::net::CitySaracs::kNoGate)
          exitGateChosen = world->setExitGate(cityLeave.city, citySaracs->inst, citySaracs->gate);
        if (!exitGateChosen && citySaracs->total == cityLeave.saracs.size())
          exitGateChosen = world->chooseExitGate(cityLeave.city, cityLeave.saracs);
        cityLeave.waiting = false;
      }
    }
    return true;
  }
  if (type == sarac::net::MsgType::DockFlight) {  // 0x21
    if (auto dockFlight = sarac::net::decodeDockFlight(msg); dockFlight && world)
      world->applyDockFlight(dockFlight->inst, dockFlight->gate);
    return true;
  }
  // A263: police boats
  if (type == sarac::net::MsgType::PoliceBoatState) {  // 0x28 / 0x9B / 0x29 / 0x2A
    if (auto policeBoatState = sarac::net::decodePoliceBoatState(msg); policeBoatState && world) {
      const int age = int(std::clamp<int64_t>(netC->clock().serverTime(now) - policeBoatState->time, 0, 600000));
      auto unitVec = [](int16_t x, int16_t y, int16_t z) {
        return sarac::Vec3{x / 1024.0f, y / 1024.0f, z / 1024.0f};
      };
      world->applyPoliceState(
          policeBoatState->kind, policeBoatState->city, policeBoatState->boat, policeBoatState->state,
          policeBoatState->target,
          sarac::net::nearestImage(
              {float(policeBoatState->pos[0]), float(policeBoatState->pos[1]), float(policeBoatState->pos[2])},
              world->ownReport().pos),
          unitVec(policeBoatState->dir[0], policeBoatState->dir[1], policeBoatState->dir[2]), age);
    }
    return true;
  }
  if (type == sarac::net::MsgType::PoliceDestroyed) {  // 0x3A -> FUN_004a5030
    if (auto policeDestroyed = sarac::net::decodePoliceDestroyed(msg); policeDestroyed && world)
      world->policeDestroyed(
          policeDestroyed->city, policeDestroyed->boat,
          int(std::clamp<int64_t>(netC->clock().serverTime(now) - policeDestroyed->time, 0, 600000)));
    return true;
  }
  // A262: outposts
  if (type == sarac::net::MsgType::OutpostInfo) {  // 0x41 -> FUN_004a5b70
    if (auto outpostInfo = sarac::net::decodeOutpostInfo(msg); outpostInfo && !outpostInfo->request && world) {
      std::vector<std::array<int, 4>> boxes;
      std::vector<std::string> names;
      for (const auto& platform : outpostInfo->platforms) {
        boxes.push_back({platform.box, platform.damage, platform.playerCity, platform.rank});
        names.push_back(platform.name);
      }
      world->applyOutpostInfo(outpostInfo->outpost, outpostInfo->home, boxes, names);
    }
    return true;
  }
  if (type == sarac::net::MsgType::OutpostBox) {  // 0x42 / 0x43 / 0x44 / 0x45
    if (auto outpostBox = sarac::net::decodeOutpostBox(msg); outpostBox && world) {
      const bool own = outpostBox->station == me;
      if (outpostBox->stage == 0) {
        world->outpostLaunch(
            outpostBox->outpost, outpostBox->platform, outpostBox->city, own, outpostBox->refused,
            sarac::Vec3{float(outpostBox->pos[0]), float(outpostBox->pos[1]), float(outpostBox->pos[2])},
            {outpostBox->dir[0], outpostBox->dir[1], outpostBox->dir[2]});
      } else if (!outpostBox->refused) {  // 0x45 FUN_004a6040: nothing (the box is lost)
        world->applyOutpostBox(outpostBox->outpost, outpostBox->platform, outpostBox->city, outpostBox->damage,
                               outpostBox->playerCity, outpostBox->rank, outpostBox->name);
      }
    }
    return true;
  }
  if (type == sarac::net::MsgType::OutpostDamage) {  // 0x70 -> FUN_004a7a20
    if (auto outpostDamage = sarac::net::decodeOutpostDamage(msg); outpostDamage && world)
      if (world->applyOutpostDamage(outpostDamage->outpost, outpostDamage->platform, outpostDamage->damage,
                                    outpostDamage->destroyed) &&
          front.currentOutpost == outpostDamage->outpost && front.state() == FrontEnd::State::Department)
        front.leaveDepartment();  // docked there: the department closes (dialog +0x6C = 0)
    return true;
  }
  if (type == sarac::net::MsgType::OutpostMission) {  // 0x73 / 0x75
    if (auto outpostMission = sarac::net::decodeOutpostMission(msg); outpostMission && world)
      world->outpostMission(outpostMission->outpost, outpostMission->city, outpostMission->start);
    return true;
  }
  if (type == sarac::net::MsgType::OutpostAlarm) {  // 0x8F
    if (auto outpostAlarm = sarac::net::decodeOutpostAlarm(msg); outpostAlarm && world)
      world->outpostAlarm(outpostAlarm->outpost);
    return true;
  }
  if (type == sarac::net::MsgType::OutpostPlayer) {  // 0x7B
    if (auto outpostPlayer = sarac::net::decodeOutpostPlayer(msg); outpostPlayer && world)
      world->outpostPlayer(outpostPlayer->outpost, outpostPlayer->platform, outpostPlayer->city, outpostPlayer->rank);
    return true;
  }
  if (type == sarac::net::MsgType::PoliceFire) {  // own: the server's police shot
    if (auto policeFire = sarac::net::decodePoliceFire(msg); policeFire && world && policeFire->target == me) {
      const sarac::Vec3 pos = sarac::net::nearestImage(
          {float(policeFire->pos[0]), float(policeFire->pos[1]), float(policeFire->pos[2])}, world->ownReport().pos);
      world->policeFire(
          policeFire->city, policeFire->boat, pos,
          sarac::Vec3{policeFire->dir[0] / 1024.0f, policeFire->dir[1] / 1024.0f, policeFire->dir[2] / 1024.0f});
    }
    return true;
  }
  return false;
}

// hits, kills, weapons and mines of others, docking and towing between SARACs; false: not one of these
bool OnlineSession::handleCombatMessage(net::MsgType type, const std::vector<uint8_t>& msg, bool atSea) {
  std::unique_ptr<World>& world = world_;
  const uint16_t me = netC->welcome().station;
  if (type == sarac::net::MsgType::HitsTaken) {
    if (auto hits = sarac::net::decodeHits(msg, true)) {
      if (atSea)
        for (const auto& hit : hits->entries)
          world->applyRemoteHit(hits->station, netC->peerName(hits->station), hit.kind, hit.value, hit.amount);
      netHitsApplied = std::max(netHitsApplied, hits->seq);  // confirmed with the next cargo report
    }
  } else if (type == sarac::net::MsgType::KillNotice) {
    if (auto killNotice = sarac::net::decodeKillNotice(msg)) {
      // texts 40 "hat Dich zerstört", 41 "Du bist abgestürzt", 150 "Du tötetest"; third parties: own wording (A211)
      std::string text;
      if (killNotice->victim == me)
        text = killNotice->shooter ? killNotice->shooterName + " " + world->text(40)
               : killNotice->cause == 0x0E || killNotice->cause == 0x12 ? world->text(41)
                                                                        : std::string();
      else if (killNotice->shooter == me) text = world->text(150) + " " + killNotice->victimName;
      else if (killNotice->shooter)
        text = killNotice->shooterName + " hat " + killNotice->victimName + " zerst\xF6rt";
      else if (killNotice->cause >= 0x0E) text = killNotice->victimName + " wurde zerst\xF6rt";
      if (!text.empty()) world->showNetMessage(text);
      const auto peer = netC->peers().find(killNotice->shooter);  // the shooter's team: his record +0x2BC (city)
      if (killNotice->victim == me && atSea) world->serverDestroyed();  // the server's damage book destroyed it
      world->noteKillNotice(killNotice->cause, killNotice->shooter != 0, killNotice->shooter == me,
                            killNotice->victim == me, peer == netC->peers().end() ? 0 : int(peer->second.city));
    }
  } else if (type == sarac::net::MsgType::WeaponEnded) {
    if (auto weaponEnded = sarac::net::decodeWeaponEnded(msg); weaponEnded && atSea)  // original 0x0F -> FUN_004a3290
      world->remoteWeaponEnded(weaponEnded->station, weaponEnded->type, weaponEnded->id,
                               sarac::net::nearestImage({float(weaponEnded->pos[0]), float(weaponEnded->pos[1]),
                                                         float(weaponEnded->pos[2])},
                                                        world->ownReport().pos));
  } else if (type == sarac::net::MsgType::Mines) {  // the server's mines in sight (A216)
    if (auto mineList = sarac::net::decodeMineList(msg)) {  // also in the city: the server does not repeat them
      std::vector<World::ServerMine> ms;
      for (const auto& mine : mineList->mines)
        ms.push_back({mine.id, mine.owner, mine.kind,
                      sarac::net::nearestImage({float(mine.pos[0]), float(mine.pos[1]), float(mine.pos[2])},
                                               world->ownReport().pos),
                      (mine.flags & sarac::net::MineManual) != 0, (mine.flags & sarac::net::MineStealth) != 0,
                      (mine.flags & sarac::net::MineFixed) != 0});
      world->applyServerMines(ms);
    }
  } else if (type == sarac::net::MsgType::MineGone) {
    if (auto mineGone = sarac::net::decodeMineGone(msg))
      world->serverMineGone(
          mineGone->id,
          sarac::net::nearestImage({float(mineGone->pos[0]), float(mineGone->pos[1]), float(mineGone->pos[2])},
                                   world->ownReport().pos),
          mineGone->exploded);
  } else if (type == sarac::net::MsgType::DockRequest) {  // 0x1C -> FUN_004c0130
    if (auto dockRequest = sarac::net::decodeDockRequest(msg); dockRequest && atSea) {
      const Vec3 pos = sarac::net::nearestImage(
          {float(dockRequest->pos[0]), float(dockRequest->pos[1]), float(dockRequest->pos[2])},
          world->ownReport().pos);
      sarac::DockPose pose;
      pose.pos[0] = int(pos.x);
      pose.pos[1] = int(pos.y);
      pose.pos[2] = int(pos.z);
      for (int k = 0; k < 3; ++k) {
        pose.fwd[k] = dockRequest->fwd[k];
        pose.up[k] = dockRequest->up[k];
      }
      world->dockRequestFrom(dockRequest->station, pose);
    }
  } else if (type == sarac::net::MsgType::DockAccept) {  // 0x1D -> FUN_004c0610
    if (auto dockAccept = sarac::net::decodeDockAccept(msg); dockAccept && atSea)
      world->dockAcceptFrom(dockAccept->station);
  } else if (type == sarac::net::MsgType::DockRelease) {  // 0xB8 -> FUN_004aa570
    if (auto dockRelease = sarac::net::decodeDockRelease(msg); dockRelease && atSea)
      world->dockReleaseFrom(dockRelease->station);
  } else if (type == sarac::net::MsgType::TowRequest) {  // 0xA7 -> FUN_004a8ef0
    if (auto towRequest = sarac::net::decodeTowRequest(msg); towRequest && atSea)
      world->towRequestFrom(towRequest->station);
  } else if (type == sarac::net::MsgType::TowAnswer) {  // 0xA8 FUN_004a8f80 / 0xA9 FUN_004a8ff0
    if (auto towAnswer = sarac::net::decodeTowAnswer(msg); towAnswer && atSea)
      world->towAnswerFrom(towAnswer->station, towAnswer->accept);
  } else if (type == sarac::net::MsgType::CityEntered) {  // 0x01 exit code 3 -> FUN_004a33c0
    if (auto cityEntered = sarac::net::decodeCityEntered(msg); cityEntered && atSea) {
      world->cityEnteredBy(cityEntered->station, cityEntered->city);
      world->ownerLeft(cityEntered->station);  // A215: 0x01 -> his copies end (torpedo copies explode)
    }
  } else if (type == sarac::net::MsgType::TowRelease) {  // 0x2D -> FUN_004a5120
    if (auto towRelease = sarac::net::decodeTowRelease(msg); towRelease && atSea)
      world->towReleaseFrom(towRelease->station);
  } else {
    return false;
  }
  return true;
}

// radio, trade, private chat, the search for a player and the score lists
void OnlineSession::handleChatMessage(net::MsgType type, const std::vector<uint8_t>& msg) {
  FrontEnd& front = front_;
  std::unique_ptr<World>& world = world_;
  if (type == sarac::net::MsgType::ChatRelay) {  // 0x08 -> Chat_AddMessage FUN_0041c740 (sender station)
    if (auto chatRelay = sarac::net::decodeChatRelay(msg); chatRelay && world) {
      world->radioReceive(chatRelay->channel, chatRelay->name, chatRelay->text, chatRelay->station);
      front.radioRefresh();  // radio screen open: FUN_004e7180 on every new message
      front.tradeRefresh();  // trade dialog open: FUN_004ed820(1000, 1000) from Chat_AddMessage (0x41c9d3)
    }
  } else if (type == sarac::net::MsgType::Trade) {  // 0x2F..0x34 -> FUN_004a58d0..FUN_004a59c0 (React6)
    if (auto trade = sarac::net::decodeTrade(msg); trade && world && trade->station == world->trade().partner()) {
      const auto& item = trade->item;
      world->trade().receive(
          front.player,
          {trade->kind,
           trade->answer,
           trade->amount,
           {item.bay, item.id, item.state, item.fill, item.ammo, item.damage, item.upgrades, item.packed}},
          nowMs());
    }
  } else if (type == sarac::net::MsgType::ChatPrivate) {  // 0x17 -> FUN_004a4260 -> FUN_0041ebb0
    if (auto chatPrivate = sarac::net::decodeChatPrivate(msg); chatPrivate && world) {
      // FUN_0041ebb0 (A237): "a dialog is open" = any front-end screen but the cockpit; at sea = not in a
      // city (+0x3CC); at an outpost (+0x3CD) every invitation is refused with kind 2
      front.setPrivateChat(&world->radioMut(), &world->privateChat());
      world->privateChat().receive(chatPrivate->station, chatPrivate->kind, chatPrivate->room, chatPrivate->name,
                                   nowMs(),
                                   {.dialogOpen = front.privateDialogOpen(),
                                    .jammed = world->jammed(),
                                    .atSea = front.radioAtSea(),
                                    .atOutpost = front.radioAtOutpost()});
      front.radioRefresh();
    }
  } else if (type == sarac::net::MsgType::ChatMember) {  // 0xB1 / 0xB2 -> FUN_004a9230 / FUN_004a92a0
    if (auto chatMember = sarac::net::decodeChatMember(msg); chatMember && world) {
      world->privateMember(chatMember->station, chatMember->name, chatMember->joined != 0);
      front.radioRefresh();
    }
  } else if (type == sarac::net::MsgType::ChatFound) {  // 0xB4 -> FUN_004a9310 -> event 0x2A (station)
    if (auto chatFound = sarac::net::decodeChatFound(msg)) front.radioSearchAnswer(chatFound->station, false);
  } else if (type == sarac::net::MsgType::ChatNotFound) {  // 0xB5 -> FUN_004a9360 -> event 0x2A (0)
    if (auto chatNotFound = sarac::net::decodeChatNotFound(msg)) front.radioSearchAnswer(0, chatNotFound->busy != 0);
  } else if (type == sarac::net::MsgType::ScoreList) {  // 0x23 answer + 0x11 kind 0 -> FUN_004c4c10
    if (auto scoreList = sarac::net::decodeScoreList(msg)) {
      std::vector<FrontEnd::ScoreEntry> entries;
      for (const auto& x : scoreList->entries)
        entries.push_back({x.name, x.rank, x.kills, x.downed, x.crashes, x.points});
      front.scoresReceived(entries);
    }
  } else if (type == sarac::net::MsgType::TeamScores) {
    if (auto teamScores = sarac::net::decodeTeamScores(msg)) {  // 0x7E -> city +0x170/+0x174/+0x178 (Socrates mode 6)
      std::array<std::array<int, 3>, 4> teams{};
      for (int k = 0; k < 4; ++k)
        teams[size_t(k)] = {teamScores->team[k].kills, teamScores->team[k].losses, teamScores->team[k].crashes};
      world->setTeamScores(teams);
    }
  }
}

}  // namespace sarac
