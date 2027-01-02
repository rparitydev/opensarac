// Self test netCargo, part: refineries online (A251)
#include "selftest/net_cargo.h"

namespace {

// A254: torpedo towers, repairs and the alarm on a refinery.
// given: Bob owns refinery 1, Ada is near it with a tower unit
// when:  Ada launches a tower on his refinery, towers arrive without a launch or device, Ada hits the tower, both
//        repair it and Ada's mine goes off near it
// then:  foreign launches, arrivals without launch and foreign / undamaged repairs are refused (0x55..0x5A,
//        0x64..0x67); one alarm goes to Bob's home city (0x8E); the server deals the mine blast itself; the tower
//        falls at its strength
void refineryTowers(CargoSession& cargo, bool& towers) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  auto& gd = cargo.gd;
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  Server::Session& bobSession = cargo.bobSession;
  SubState& bobState = cargo.bobState;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  Server::Session& adaSession = sess(adaStation);
  int tk = -1;
  for (int j = 0; j < int(rb.refinery(1).places.size()) && tk < 0; ++j)
    if (rb.refinery(1).places[size_t(j)].torpedo) tk = j;
  int towerId = -1;
  for (const CatalogItem& ci : srv->gameData().catalog().items)
    if (ci.keyword == "WEAPON_TORPEDO_TOWER") towerId = ci.id;
  const RefineryPlace& tp = rb.refinery(1).places[size_t(tk)];
  auto goTo = [&](Client& client, SubState& st, Server::Session& who) {
    st.flags = SubState::Teleported;
    st.pos[0] = wrapWorld(float(tp.x));
    st.pos[2] = wrapWorld(float(tp.z));
    client.setOwnState(st);
    pump([&] { return who.state.pos[0] == st.pos[0] && who.state.pos[2] == st.pos[2]; }, 2000);
  };
  auto alarms = [&](size_t who, size_t from) {
    int count = 0;
    for (size_t i = from; i < inbox[who].size(); ++i) count += peekType(inbox[who][i]) == MsgType::RefineryAlarm;
    return count;
  };
  auto repairs = [&](size_t who, size_t from) {
    std::vector<RefineryRepair> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::RefineryRepair) result.push_back(*decodeRefineryRepair(inbox[who][i]));
    return result;
  };
  const int rt = srv->refusedRefinery();
  SubState adaState;
  goTo(ada, adaState, adaSession);
  goTo(bob, bobState, bobSession);
  inv::Item tower;
  tower.id = towerId;
  tower.damage = 30 * 10000;
  adaSession.items.push_back(tower);
  ada.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);  // not her refinery
  bob.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);  // no tower device
  bob.send(encode(RefineryBox{1, uint8_t(tk), 1, 1, false}), Delivery::Reliable);  // arrival without launch
  pump([&] { return srv->refusedRefinery() == rt + 3; }, 2000);
  auto towersIn = [&](const inv::Items& items) {
    return std::count_if(items.begin(), items.end(), [&](const inv::Item& item) { return item.id == towerId; });
  };
  const bool adaKept = towersIn(adaSession.items) == 1;
  std::erase_if(adaSession.items, [&](const inv::Item& item) { return item.id == towerId; });
  bobSession.items.push_back(tower);
  bob.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);
  bob.send(encode(RefineryBox{1, uint8_t(tk), 1, 1, false}), Delivery::Reliable);
  pump([&] { return tp.level == 1; }, 2000);
  const bool placed =
      tp.level == 1 && tp.damage == 30 * 10000 && towersIn(bobSession.items) == 0 && srv->refusedRefinery() == rt + 3;
  // Ada hits the tower: 30 + 100 = 130 < 150; one alarm (Bob's home city), the second hit within 110 s none
  const size_t al = inbox[0].size();
  adaSession.lastShotMs = now;
  ada.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
  pump([&] { return tp.damage == 130 * 10000 && alarms(0, al) == 1; }, 2000);
  const bool hitT = tp.level == 1 && tp.damage == 130 * 10000 && alarms(0, al) == 1;
  // repair: Ada refused, Bob pays towerRepairPrice with the device's rate
  int rate = 0;
  for (const CatalogItem& ci : srv->gameData().catalog().items)
    if (ci.keyword == "WEAPON_TORPEDO_TOWER") rate = ci.numbers.empty() ? 0 : ci.numbers[0];
  const int price = towerRepairPrice(tp, rate);
  bobSession.player.account = price + 7;
  const size_t ra = inbox[0].size(), rbx = inbox[1].size();
  ada.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);
  bob.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);
  bob.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);  // undamaged now
  pump([&] { return repairs(0, ra).size() == 1 && repairs(1, rbx).size() == 2; }, 2000);
  const auto rpa = repairs(0, ra), rpb = repairs(1, rbx);
  const bool repaired = price > 0 && rpa.size() == 1 && rpa[0].kind == 2 && rpb.size() == 2 && rpb[0].kind == 1 &&
                        rpb[1].kind == 2 && tp.damage == 0 && bobSession.player.account == 7 &&
                        srv->refusedRefinery() == rt + 5;
  // A259: a manual mine of Ada goes off 500 cm above the tower's ground - the server deals the blast
  // itself (0xA1, mineBlast: full 30 points within 4000 cm)
  const int mh0 = srv->refineryMineHits();
  adaState.pos[1] = int32_t(gd.groundHeight(float(tp.x), float(tp.z))) + 500;
  adaState.flags = SubState::Teleported;
  pump(
      [&] {
        ada.setOwnState(adaState);
        return adaSession.state.pos[1] == adaState.pos[1];
      },
      3000);
  ada.send(encode(MineLay{0, {adaState.pos[0], adaState.pos[1], adaState.pos[2]}, 0, 0, 30, MineManual}),
           Delivery::Reliable);
  pump([&] { return !srv->mines().mines().empty(); }, 2000);
  ada.send(encodeMineIgnite(), Delivery::Reliable);
  pump([&] { return srv->refineryMineHits() > mh0; }, 3000);
  // (units of the refinery near the tower take their share as well)
  const bool mineT = srv->refineryMineHits() > mh0 && tp.level == 1 && tp.damage == 30 * 10000;
  // destroyed: 30 + 100 + 100 >= 150, no second alarm
  adaSession.lastShotMs = now + 1;
  ada.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
  ada.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
  pump([&] { return tp.level == 0; }, 2000);
  const bool destroyedT = tp.level == 0 && tp.damage == 0 && alarms(0, al) == 1;
  std::printf("  towers: foreign %d, set %d, hit %d, repair %d (price %d), mine %d, destroyed %d\n", adaKept, placed,
              hitT, repaired, price, mineT, destroyedT);
  towers = CK(tk >= 0) && CK(towerId >= 0) && CK(adaKept) && CK(placed) && CK(hitT) && CK(repaired) && CK(mineT) &&
           CK(destroyedT);
}

// A258: the account is the server's.
// given: Ada docked with the server's credits
// when:  she buys a licence, the dry dock, the shipyard and the teleporter, transfers money and sends forged
//        credits or repairs
// then:  the server prices everything with the client's own code and books it; forged credits and repairs are
//        refused
void refineryAccountPrices(CargoSession& cargo, sarac::server::Server::Session& adaSession, bool& stockNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  auto& cfg = cargo.cfg;
  sarac::net::Client& ada = cargo.ada;
  Server::Session& bobSession = cargo.bobSession;
  const GameData& gd = srv->gameData();
  const Catalog& gcat = gd.catalog();
  const auto acc0 = adaSession.player.account;
  const auto items0 = adaSession.items;
  const int class0 = adaSession.player.saracType;
  int ax = 0, az = 0, aw = 0, ad = 0;
  gd.cityArea(1, ax, az, aw, ad);
  SubState inCity;
  inCity.flags = SubState::Teleported;
  inCity.pos[0] = wrapWorld(float(ax + aw / 2));
  inCity.pos[1] = 100;
  inCity.pos[2] = wrapWorld(float(az + ad / 2));
  ada.setOwnState(inCity);
  pump([&] { return adaSession.state.pos[0] == inCity.pos[0]; }, 2000);
  adaSession.player.account = 5000000;
  adaSession.items.clear();
  adaSession.ship.clear();
  adaSession.shipKnown = true;
  const int rp0 = srv->refusedPurchases(), pu0 = srv->purchases(), rcr = srv->refusedCredits();
  // licence: level 3 (armour) only in Gabriel -> refused; level 1 at home = 300000
  ada.send(encode(UpgradeLicence{1 | 8, 1}), Delivery::Reliable);
  ada.send(encode(UpgradeLicence{1 | 2, 1}), Delivery::Reliable);
  pump([&] { return adaSession.player.upgradeLicense == 3; }, 2000);
  const bool licBought = adaSession.player.upgradeLicense == 3 && adaSession.player.account == 5000000 - 2 * 300000 &&
                         srv->refusedPurchases() == rp0 + 1;
  // dry dock: a damaged device repaired at the server's price
  Player dp = gd.emptyPlayer(class0);
  int slot = -1, dmg = 0;
  for (int k = 0; k < int(dp.ship.slots().size()) && slot < 0; ++k)
    if (const ShipSystems::Device* device = dp.ship.device(k); device && dp.ship.maxDamage(*device) >= 2) {
      dp.ship.setDamage(k, dp.ship.maxDamage(*device) / 2);
      if (dp.ship.repairPrice(k, false) > 0) {
        slot = k;
        dmg = dp.ship.maxDamage(*device) / 2;
      }
    }
  adaSession.ship = {{0, slot, -1, dmg, 0, 0}};
  Player chk;
  gd.playerOf(class0, {}, adaSession.ship, chk);
  DryDock dd(gcat, chk);
  dd.setPlace(false, 1);
  dd.selectSlot(slot);
  const int repPrice = [&] {  // A279: with Ada's price table and missions
    ScopedEconomy economy(srv->clientPrices(adaSession));
    ScopedMissions ms(srv->clientMissions(adaSession));
    return dd.actionPrice(DryDock::kActRepair, 0);
  }();
  // a report with the device repaired but without the dock: refused, the damage stays
  ada.send(encode(toCargo(adaSession.player.account, class0, {}, {})), Delivery::Reliable);
  pump([&] { return srv->refusedCredits() == rcr + 1; }, 2000);
  const bool fakeRepair = srv->refusedCredits() == rcr + 1 && adaSession.ship.size() == 1;
  const int accBefore = adaSession.player.account;
  // A305: in the home city before the first position report of the session
  ada.clearOwnState();
  pump([] { return false; }, 20);
  adaSession.hasState = false;
  ada.send(encode(Purchase{1, 1, int16_t(slot), 0, 0, 0}), Delivery::Reliable);
  pump([&] { return srv->purchases() == pu0 + 1; }, 2000);
  adaSession.hasState = true;
  ada.setOwnState(inCity);
  const bool repaired = repPrice > 0 && srv->purchases() == pu0 + 1 && adaSession.ship.empty() &&
                        adaSession.player.account == accBefore - repPrice;
  // nothing to repair now / a city far away: refused
  ada.send(encode(Purchase{1, 1, int16_t(slot), 0, 0, 0}), Delivery::Reliable);
  ada.send(encode(Purchase{2, 4, -1, 0, 0, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedPurchases() == rp0 + 3; }, 2000);
  // shipyard: another class at the home city's price (ShipYard::buyClass on the same copy)
  int boughtClass = -1, yardPrice = 0;
  for (int c = 0; c < gd.shipClasses() && boughtClass < 0; ++c) {
    if (c == class0) continue;
    Player yp;
    gd.playerOf(class0, {}, {}, yp);
    yp.credits = adaSession.player.account;
    yp.points = std::max(adaSession.player.score, 0);
    ShipYard y(gd.vfs(), gcat, yp, gd.classes(), gd.ranks());
    y.setPlace(false);
    if (y.buyClass(c)) {
      boughtClass = c;
      yardPrice = adaSession.player.account - yp.credits;
    }
  }
  const int accYard = adaSession.player.account;
  if (boughtClass >= 0) ada.send(encode(Purchase{4, 1, -1, boughtClass, 0, 0}), Delivery::Reliable);
  pump([&] { return srv->purchases() == pu0 + 2; }, 2000);
  const bool yard = boughtClass >= 0 && adaSession.player.saracType == boughtClass &&
                    adaSession.player.account == accYard - yardPrice;
  // teleporter: the height check and the price from the server's terrain and the last report
  const float tx = float(inCity.pos[0]) + 30000.0f, tz = float(inCity.pos[2]);
  const float ground = gd.groundHeight(tx, tz);
  int height = -1;
  for (int k = 4; k <= 300 && height < 0; ++k)
    if (teleportHeightCheck(gd.seaLevel(), ground, k) == 0) height = k;
  const int tcost = teleportLine(inCity.pos[0], inCity.pos[1], inCity.pos[2], wrapWorld(tx), wrapWorld(tz), int(ground),
                                 height, kWorldSize, kWorldSize)
                        .cost;
  const int accTel = adaSession.player.account;
  ada.send(encode(Purchase{5, 0, -1, 1, int32_t(tx), int32_t(tz)}), Delivery::Reliable);  // 1 m: too low
  ada.send(encode(Purchase{5, 0, -1, height, int32_t(tx), int32_t(tz)}), Delivery::Reliable);
  pump([&] { return srv->purchases() == pu0 + 3; }, 2000);
  const bool teleport = height >= 4 && tcost > 0 && adaSession.player.account == accTel - tcost &&
                        srv->refusedPurchases() == rp0 + 4 && adaSession.jumpPaid &&  // target kept
                        adaSession.jumpTo[0] == wrapWorld(tx) && adaSession.jumpTo[1] == wrapWorld(tz);
  // transfer: to Bob online, to the offline Cleo (MoneyTransactions), unknown name (0x24), too much
  PlayerStore tps(*db);
  PlayerRecord cleo = tps.create("Cleo", "Cleo", cfg.gameMode, 1);
  cleo.inGame = false;
  tps.update(cleo);
  const int rt0 = srv->refusedTransfers();
  const auto bobAcc = bobSession.player.account, accTr = adaSession.player.account;
  const size_t ia = inbox[0].size(), ib = inbox[1].size();
  ada.send(encode(MoneyTransfer{0, 1000, "Bob"}), Delivery::Reliable);
  ada.send(encode(MoneyTransfer{0, 2000, "Cleo"}), Delivery::Reliable);
  ada.send(encode(MoneyTransfer{0, 50, "Niemand"}), Delivery::Reliable);
  ada.send(encode(MoneyTransfer{0, accTr, "Bob"}), Delivery::Reliable);  // more than is left
  ada.send(encode(MoneyTransfer{0, 10, "Ada"}), Delivery::Reliable);     // own name
  auto transfers = [&](size_t client, size_t from) {
    std::vector<MoneyTransfer> result;
    for (size_t i = from; i < inbox[client].size(); ++i)
      if (peekType(inbox[client][i]) == MsgType::MoneyTransfer)
        result.push_back(*decodeMoneyTransfer(inbox[client][i]));
    return result;
  };
  pump([&] { return transfers(0, ia).size() == 3 && srv->refusedTransfers() == rt0 + 2; }, 2000);
  const auto ta = transfers(0, ia), tb = transfers(1, ib);
  const auto cleoRows = tps.moneyTransactions(cleo.index);
  const bool transfer = ta.size() == 3 && ta[0].result == 0 && ta[1].result == 0 && ta[1].name == "Cleo" &&
                        ta[2].result == 2 && ta[2].name == "Niemand" && tb.size() == 1 && tb[0].result == 1 &&
                        tb[0].amount == 1000 && tb[0].name == "Ada" && bobSession.player.account == bobAcc + 1000 &&
                        adaSession.player.account == accTr - 3000 && cleoRows.size() == 1 &&
                        cleoRows[0].amount == 2000 && cleoRows[0].name == "Ada" && srv->refusedTransfers() == rt0 + 2;
  std::printf(
      "  account: licence %d, repair %d (%d), false repair %d, shipyard %d (class %d, %d), "
      "teleport %d (%d m, %d), transfer %d\n",
      licBought, repaired, repPrice, fakeRepair, yard, boughtClass, yardPrice, teleport, height, tcost, transfer);
  stockNet = stockNet && CK(licBought) && CK(fakeRepair) && CK(repaired) && CK(yard) && CK(teleport) && CK(transfer);
  adaSession.player.account = acc0;
  adaSession.items = items0;
  adaSession.player.saracType = class0;
  adaSession.ship.clear();
  adaSession.player.upgradeLicense = 0;
}

// A257: the factory of a refinery.
// given: Bob's refinery 3 with stock, Ada as a customer
// when:  Ada queues, orders with a goods container, upgrades without licence, runs or starts production, takes
//        from an empty store, buys without docking and gives back a licence; Bob orders; Ada buys a piece
// then:  Ada's actions are refused; Bob's order is produced from the stock, a piece is taken and one bought by
//        Ada (the price to the refinery account)
void refineryFactory(CargoSession& cargo, sarac::server::Server::Session& adaSession, int bayA, int bayB,
                     sarac::net::SubState& c3, int fill, size_t& ib, const sarac::Refinery& rf3, int& veg,
                     bool& stockNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  Server::Session& bobSession = cargo.bobSession;
  const auto& rb = srv->refineries();
  const int rf0 = srv->refusedRefinery();
  const auto made = reftrade::producible(cat);
  const CatalogItem* prod = nullptr;
  int need = 1000;
  RefineryEconomy one;
  one.deposit(veg, fill / 2);
  for (const CatalogItem* item : made) {
    int pieces = 1;
    for (int kk = 0; kk < 3; ++kk) {
      const int have = one.resource(cat, kk), cst = RefineryEconomy::cost(cat, *item, kk);
      if (cst > 0) pieces = std::max(pieces, have > 0 ? (cst + have - 1) / have : 1000);
    }
    if (pieces < need) {
      need = pieces;
      prod = item;
    }
  }
  ib = inbox[1].size();
  bob.setOwnState(c3);
  ada.setOwnState(c3);
  pump([&] { return bobSession.state.pos[0] == c3.pos[0] && adaSession.state.pos[0] == c3.pos[0]; }, 2000);
  const int stored0 = rb.stockOf(3).totalUnits();
  for (int n = 0; n < 2 * need && n < 8; ++n) {  // goods for two pieces (Bob's put, the server repeats it)
    bobSession.items = {inv::Item{bayB, veg, 0, fill, -1, 0, 0, 0}};
    bob.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
    pump([&] { return bobSession.items.empty(); }, 2000);
  }
  const bool enough = need <= 4 && rb.stockOf(3).totalUnits() == stored0 + 2 * need * (fill / 2);
  const int pid = prod ? prod->id : 0;
  ada.send(encode(RefineryQueue{3, {{pid, 1, 0}}}), Delivery::Reliable);          // not hers
  bob.send(encode(RefineryQueue{3, {{veg, 1, 0}}}), Delivery::Reliable);          // goods are not made
  bob.send(encode(RefineryQueue{3, {{pid, 1, 1}}}), Delivery::Reliable);          // level 1 without licence
  ada.send(encode(RefineryOwnerAction{3, 2, 1}), Delivery::Reliable);             // not hers
  ada.send(encode(RefineryGoods{3, 4, 0, 0, 0, -1}), Delivery::Reliable);         // not hers
  bob.send(encode(RefineryGoods{3, 5, 0, 0, 0, int16_t(bayB)}), Delivery::Reliable);  // store empty
  ada.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);  // not docked
  pump([&] { return srv->refusedRefinery() == rf0 + 7; }, 2000);
  const bool refused7 = srv->refusedRefinery() == rf0 + 7 && rb.stockOf(3).queue.empty();
  bob.send(encode(RefineryQueue{3, {{pid, 2, 0}}}), Delivery::Reliable);
  pump([&] { return !rb.stockOf(3).queue.empty(); }, 2000);
  bob.send(encode(RefineryGoods{3, 4, 0, 0, 0, -1}), Delivery::Reliable);  // produce
  pump([&] { return !rb.stockOf(3).produced.empty() || rb.stockOf(3).queue.empty(); }, 2000);
  const int madeNow = rb.stockOf(3).producedCount();
  // Bob takes one piece into his cargo, Ada docks and buys one
  bobSession.items.clear();
  bob.send(encode(RefineryGoods{3, 5, 0, 0, 0, int16_t(bayB)}), Delivery::Reliable);
  pump([&] { return !bobSession.items.empty(); }, 2000);
  const bool taken = madeNow > 0 && bobSession.items.size() == 1 && bobSession.items[0].id == pid;
  ada.send(encode(RefineryVisit{3, 1}), Delivery::Reliable);
  pump([&] { return adaSession.visiting == 3; }, 2000);
  // DAT_006427fc: visit announced, then sailed away - buying from afar is refused
  SubState farA = c3;
  farA.pos[0] = wrapWorld(float(rf3.x) + 60000.0f);
  ada.setOwnState(farA);
  pump([&] { return adaSession.state.pos[0] == farA.pos[0]; }, 2000);
  const int rfFar = srv->refusedRefinery();
  adaSession.items.clear();
  adaSession.player.account = 10000000;
  ada.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rfFar + 1; }, 2000);
  const bool farRefused = srv->refusedRefinery() == rfFar + 1 && adaSession.items.empty() && adaSession.visiting == 3;
  if (!farRefused)
    std::printf("  farRefused: refused %d (+%d), items %zu, visiting %d, pos %d/%d, speed %d, future %d, jumps %d\n",
                srv->refusedRefinery(), srv->refusedRefinery() - rfFar, adaSession.items.size(), adaSession.visiting,
                adaSession.state.pos[0], farA.pos[0], srv->refusedSpeed(), srv->futureReports(), srv->refusedJumps());
  ada.setOwnState(c3);
  pump([&] { return adaSession.state.pos[0] == c3.pos[0]; }, 2000);
  adaSession.items.clear();
  adaSession.player.account = 10000000;
  const int64_t accB = rb.owner(3).account;
  ada.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);
  pump([&] { return !adaSession.items.empty(); }, 2000);
  const int piece = prod ? [&] {  // A279: with Ada's price table and missions
    ScopedEconomy economy(srv->clientPrices(adaSession));
    ScopedMissions ms(srv->clientMissions(adaSession));
    return buyPrice(*prod, false);
  }()
                         : 0;
  const bool bought = madeNow > 1 && adaSession.items.size() == 1 && adaSession.items[0].id == pid &&
                      adaSession.player.account == 10000000 - piece && rb.owner(3).account == accB + piece &&
                      rb.stockOf(3).producedCount() == madeNow - 2;
  bob.send(encode(RefineryOwnerAction{3, 2, 1}), Delivery::Reliable);
  pump([&] { return rb.owner(3).autoProduction; }, 2000);
  // licences: bought only in a city (price from the server's account), never given back
  adaSession.player.upgradeLicense = 1;
  const int rpl = srv->refusedPurchases();
  ada.send(encode(UpgradeLicence{3, 1}), Delivery::Reliable);  // far from Passage
  pump([&] { return srv->refusedPurchases() == rpl + 1; }, 2000);
  ada.send(encode(UpgradeLicence{0}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rf0 + 9; }, 2000);
  const bool licence =
      adaSession.player.upgradeLicense == 1 && srv->refusedRefinery() == rf0 + 9 && srv->refusedPurchases() == rpl + 1;
  ada.send(encode(RefineryVisit{3, 0}), Delivery::Reliable);
  pump([&] { return adaSession.visiting == -1; }, 2000);
  std::printf(
      "  production: %s from %d containers, refused %d, made %d, taken %d, bought %d (%d), "
      "automatic %d, licence %d\n",
      prod ? prod->name.c_str() : "-", need, refused7, madeNow, taken, bought, piece, rb.owner(3).autoProduction,
      licence);
  stockNet = stockNet && CK(prod) && CK(enough) && CK(refused7) && CK(farRefused) && CK(madeNow == 2) && CK(taken) &&
             CK(bought) && CK(rb.owner(3).autoProduction) && CK(licence);
  adaSession.player.upgradeLicense = 0;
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
  auto camMsg = [](uint8_t kind, const Player::Camera& camera) {
    sarac::net::Camera message;
    message.kind = kind;
    message.cameras = {toCameraEntry(camera)};
    return encode(message);
  };
  ada.send(camMsg(0, cam), Delivery::Reliable);
  ada.send(camMsg(0, farCam), Delivery::Reliable);
  ada.send(camMsg(0, cam), Delivery::Reliable);
  ada.send(camMsg(1, farCam), Delivery::Reliable);
  pump([&] { return srv->refusedCameras() == rc0 + 3; }, 2000);
  auto camsA = sarac::server::loadCameras(*db, adaSession.player.index);
  const bool camSet = srv->refusedCameras() == rc0 + 3 && camsA.size() == 1 && camsA[0].name == "Bucht" &&
                      camsA[0].yaw == 125 && camsA[0].time == netWall && fromCameraEntry(camsA[0]).name == "Bucht";
  ada.send(camMsg(1, cam), Delivery::Reliable);
  pump([&] { return sarac::server::loadCameras(*db, adaSession.player.index).empty(); }, 2000);
  const bool camDel = sarac::server::loadCameras(*db, adaSession.player.index).empty();
  std::printf("  cameras: set %d, deleted %d, refused %d\n", camSet, camDel, srv->refusedCameras() - rc0);
  stockNet = stockNet && CK(camSet) && CK(camDel);
  refineryAccountPrices(cargo, adaSession, stockNet);
}

// A260: transport ships of a refinery.
// given: Bob's refinery 3 with money on its account
// when:  Ada and Bob call ships, report way times, hits, mines and arrivals (some forged, some early)
// then:  Ada's call, a bad city, a call without money, Ada's way time, a second way time, a hit without launch,
//        a hit above MaxHit and an early arrival are refused; Bob's ship flies (way time clamped), takes a hit and
//        a mine, is stored, arrives and pays; a second one destroyed by Ada gives her the cargo (the containers
//        catchable) and points; the automatic one starts from the refinery account above AutoAmount
void refineryTransports(CargoSession& cargo, sarac::net::SubState& c3, int& veg, bool& stockNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  Server::Session& bobSession = cargo.bobSession;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  auto& rbm = const_cast<sarac::server::RefineryBoard&>(rb);
  Server::Session& adaSession = sess(adaStation);
  const int rt0 = srv->refusedTransports();
  auto tinfos = [&](size_t who, size_t from) {
    std::vector<TransportInfo> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::TransportInfo) result.push_back(*decodeTransportInfo(inbox[who][i]));
    return result;
  };
  bob.setOwnState(c3);
  ada.setOwnState(c3);
  pump([&] { return bobSession.state.pos[0] == c3.pos[0] && adaSession.state.pos[0] == c3.pos[0]; }, 2000);
  const int home = bobSession.player.city >= 1 && bobSession.player.city <= 4 ? bobSession.player.city : 2;
  bobSession.player.city = home;
  const auto& pp = srv->cityEconomy().params;
  rbm.stock(3).goods = {{veg, 900}};
  bobSession.player.account = 100;
  const TransportReport homeCall{TransportReportKind::Call, 0, 3, uint8_t(home), 0, 0};
  ada.send(encode(homeCall), Delivery::Reliable);  // not her refinery
  bob.send(encode(TransportReport{TransportReportKind::Call, 0, 3, 5, 0, 0}), Delivery::Reliable);  // no main city
  bob.send(encode(homeCall), Delivery::Reliable);  // no money
  pump([&] { return srv->refusedTransports() == rt0 + 3; }, 2000);
  bool callRefused = srv->refusedTransports() == rt0 + 3 && srv->transports().all().empty();
  bobSession.player.account = pp.transportOwn + 50;
  {  // effective level 0 (units not ready, FUN_00552c10 -> FUN_00516ce0(1)) -> refused
    auto& r3 = const_cast<sarac::Refinery&>(rb.refinery(3));
    std::vector<long long> keep;
    for (auto& pl : r3.places) {
      keep.push_back(pl.placedS);
      if (!pl.torpedo) pl.placedS = 1LL << 40;
    }
    bob.send(encode(TransportReport{TransportReportKind::Call, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);
    pump([&] { return srv->refusedTransports() == rt0 + 4; }, 2000);
    callRefused = CK(callRefused) && CK(srv->refusedTransports() == rt0 + 4) && CK(srv->transports().all().empty()) &&
                  CK(bobSession.player.account == pp.transportOwn + 50);
    for (size_t k = 0; k < r3.places.size(); ++k) r3.places[k].placedS = keep[k];
  }
  const size_t ia = inbox[0].size(), ibb = inbox[1].size();
  bob.send(encode(TransportReport{TransportReportKind::Call, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);
  pump([&] { return tinfos(1, ibb).size() >= 2 && !tinfos(0, ia).empty(); }, 2000);
  const auto tb = tinfos(1, ibb), ta = tinfos(0, ia);
  const bool started = srv->transports().all().size() == 1 && bobSession.player.account == 50 &&
                       rb.stockOf(3).goods.empty() && tb.size() >= 2 && tb[0].kind == TransportInfoKind::Started &&
                       tb[0].flags == 0x40 && tb[1].kind == TransportInfoKind::WayTimeWanted && !ta.empty() &&
                       ta[0].kind == TransportInfoKind::Started && ta[0].flags == 0 && ta[0].city == home &&
                       ta[0].refinery == 3 && ta[0].name == "Bob";
  const uint16_t id1 = srv->transports().all().empty() ? 0 : srv->transports().all()[0].id;
  const int32_t est = srv->transports().all().empty() ? 0 : srv->transports().all()[0].wayMs;
  // way time: Ada (not the asker) refused, Bob's 1 ms clamped to the minimum, a second report refused
  ada.send(encode(TransportReport{TransportReportKind::WayTime, id1, 0, 0, 90000, 0}), Delivery::Reliable);
  bob.send(encode(TransportReport{TransportReportKind::WayTime, id1, 0, 0, 1, 0}), Delivery::Reliable);
  bob.send(encode(TransportReport{TransportReportKind::WayTime, id1, 0, 0, 90000, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 6; }, 2000);
  const ShipTransport* t1 = srv->transports().all().empty() ? nullptr : &srv->transports().all()[0];
  const int32_t wayMin = int32_t(int64_t{est} * 50 / 100);
  const bool way = t1 && t1->wayReported && t1->wayMs == wayMin && srv->refusedTransports() == rt0 + 6;
  // hits: without a launch / above MaxHit refused, 100 points and a mine of Ada (30) counted, 0x9F once
  adaSession.lastShotMs = -1000000;
  ada.send(encode(TransportReport{TransportReportKind::Hit, id1, 0, 0, 100, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 7; }, 2000);
  adaSession.lastShotMs = now;
  const size_t ia2 = inbox[0].size();
  ada.send(encode(TransportReport{TransportReportKind::Hit, id1, 0, 0, 131, 0}), Delivery::Reliable);
  ada.send(encode(TransportReport{TransportReportKind::Hit, id1, 0, 0, 100, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 8 && t1 && t1->damage == 100 && !tinfos(0, ia2).empty(); }, 2000);
  const auto notices = tinfos(0, ia2);
  const bool hit = t1 && t1->damage == 100 && notices.size() == 1 && notices[0].kind == TransportInfoKind::Attacked &&
                   notices[0].id == id1;
  const size_t mines0 = srv->mines().mines().size();
  adaSession.lastMineMs = -1000000;
  ada.send(encode(MineLay{
               0, {adaSession.state.pos[0], adaSession.state.pos[1], adaSession.state.pos[2]}, 0, 0, 30, MineManual}),
           Delivery::Reliable);
  pump([&] { return srv->mines().mines().size() > mines0; }, 2000);
  const uint32_t mineId = srv->mines().mines().size() > mines0 ? srv->mines().mines().back().id : 0;
  ada.send(encode(TransportReport{TransportReportKind::Mine, id1, 0, 0, 0, mineId}), Delivery::Reliable);
  // no such mine
  ada.send(encode(TransportReport{TransportReportKind::Mine, id1, 0, 0, 0, 999999}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 9 && srv->mines().mines().size() == mines0; }, 3000);
  bool mine = mineId != 0 && t1 && t1->damage == 130 && srv->mines().mines().size() == mines0;
  // the same mine reported again (the original server: once per ship and mine) -
  // the server set it off, so the report is refused and the damage stays
  ada.send(encode(TransportReport{TransportReportKind::Mine, id1, 0, 0, 0, mineId}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 10; }, 2000);
  mine = CK(mine) && CK(srv->refusedTransports() == rt0 + 10) && CK(t1 && t1->damage == 130);
  // early arrival refused; the stored list is the server's (restart)
  bob.send(encode(TransportReport{TransportReportKind::Arrived, id1, 0, 0, 0, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedTransports() == rt0 + 11; }, 2000);
  sarac::server::TransportBoard tb2;
  sarac::server::loadTransports(*db, tb2);
  const bool stored = srv->refusedTransports() == rt0 + 11 && tb2.all() == srv->transports().all();
  // arrival after the way time: the city pays Bob (0x25 kind 4)
  CityEconomy eco = srv->cityEconomy();
  const int64_t expect = eco.transportRevenue(home, {{veg, 900}});
  const int acc1 = bobSession.player.account;
  const size_t ib3 = inbox[1].size();
  netWall += wayMin / 1000 + 2;
  pump([&] { return srv->transports().all().empty(); }, 2000);
  pump(
      [&] {
        for (size_t i = ib3; i < inbox[1].size(); ++i)
          if (peekType(inbox[1][i]) == MsgType::Money) return true;
        return false;
      },
      2000);
  std::optional<Money> paid;
  for (size_t i = ib3; i < inbox[1].size(); ++i)
    if (peekType(inbox[1][i]) == MsgType::Money) paid = decodeMoney(inbox[1][i]);
  const bool arrived = srv->transports().all().empty() && srv->transportsArrived() == 1 && expect > 0 &&
                       bobSession.player.account == acc1 + expect && paid && paid->kind == 4 && paid->amount == expect;
  // a second ship destroyed by Ada: 5 hits of 130 >= 600; 0x6C to Bob, 0x78 with the cargo to Ada, the
  // containers catchable near her (WreckItem), her points from the server
  rbm.stock(3).goods = {{veg, 900}};
  bobSession.player.account = pp.transportOther + 10;
  const int other = home == 1 ? 2 : 1;
  bob.send(encode(TransportReport{TransportReportKind::Call, 0, 3, uint8_t(other), 0, 0}), Delivery::Reliable);
  pump([&] { return srv->transports().all().size() == 1; }, 2000);
  const uint16_t id2 = srv->transports().all().empty() ? 0 : srv->transports().all()[0].id;
  const bool otherPrice = bobSession.player.account == 10 && id2 != 0 && id2 != id1;
  const int score0 = adaSession.player.score;
  const size_t ia4 = inbox[0].size(), ib4 = inbox[1].size();
  adaSession.lastShotMs = now + 5;
  for (int shot = 0; shot < 5; ++shot)
    ada.send(encode(TransportReport{TransportReportKind::Hit, id2, 0, 0, 130, 0}), Delivery::Reliable);
  pump([&] { return srv->transports().all().empty(); }, 2000);
  pump(
      [&] {
        const auto adaInfos = tinfos(0, ia4), bobInfos = tinfos(1, ib4);
        return !adaInfos.empty() && adaInfos.back().kind == TransportInfoKind::DestroyedByReceiver &&
               !bobInfos.empty() && bobInfos.back().kind == TransportInfoKind::Destroyed;
      },
      2000);
  const auto da = tinfos(0, ia4), db4 = tinfos(1, ib4);
  const bool destroyed =
      srv->transports().all().empty() && !da.empty() && da.back().kind == TransportInfoKind::DestroyedByReceiver &&
      da.back().goods.size() == 1 && da.back().goods[0].second == 900 && !db4.empty() &&
      db4.back().kind == TransportInfoKind::Destroyed && srv->wrecks() == 1 && adaSession.player.score > score0;
  const int wreck = srv->config().gameMode >= 0 ? 152 : 0;
  const size_t g0 = adaSession.granted.size();
  ada.send(encode(Pickup{-77, int16_t(wreck)}), Delivery::Reliable);
  pump([&] { return adaSession.granted.size() > g0; }, 2000);
  const bool salvage = adaSession.granted.size() == g0 + 1 && adaSession.granted.back().id == wreck;
  adaSession.granted.resize(g0);
  // automatic: on with more than AutoAmount units, paid from the refinery account
  rbm.stock(3).goods = {{veg, 21500}};
  rbm.changeAccount(3, pp.transportOwn);
  const int64_t racc = rb.owner(3).account;
  bob.send(encode(RefineryOwnerAction{3, 1, 1}), Delivery::Reliable);
  pump([&] { return srv->transports().all().size() == 1; }, 2000);
  const bool autoT = srv->transports().all().size() == 1 && srv->transports().all()[0].automatic &&
                     rb.owner(3).account == racc - pp.transportOwn && rb.stockOf(3).goods.empty();
  netWall += 3600;
  pump([&] { return srv->transports().all().empty(); }, 2000);
  bob.send(encode(RefineryOwnerAction{3, 1, 0}), Delivery::Reliable);
  pump([&] { return !rb.owner(3).autoTransport; }, 2000);
  std::printf(
      "  transports: refused %d, started %d, flight time %d (%d ms), hit %d, mine %d, stored %d, "
      "arrived %d (%lld), foreign city %d, destroyed %d, salvage %d, automatic %d\n",
      callRefused, started, way, wayMin, hit, mine, stored, arrived, (long long)expect, otherPrice, destroyed, salvage,
      autoT);
  stockNet = stockNet && CK(callRefused) && CK(started) && CK(way) && CK(hit) && CK(mine) && CK(stored) &&
             CK(arrived) && CK(otherPrice) && CK(destroyed) && CK(salvage) && CK(autoT) &&
             CK(srv->transports().all().empty());
}

// A291: the server flies the tower torpedo itself.
// given: Ada stands where the flight of a heavy tower (0x20) of refinery 3 hits her
// when:  she keeps silent about the hit, sends forged reports (no shot, wrong damage, twice) and then an honest one
// then:  the server delivers the hit (Hits from 0, type 0x11, 45) and refuses the forged reports; the honest
//        report is booked at once and matched by the server's sure hit
void refineryTowerTorpedo(CargoSession& cargo, sarac::server::Server::Session& adaSession, sarac::net::SubState& at3,
                          sarac::net::SubState& c3, const auto& fires, int& k3, const sarac::RefineryPlace& t3,
                          const auto& typed, bool& towerSim) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  Server::Session& bobSession = cargo.bobSession;
  const sarac::server::Config& scfg = srv->config();
  const sarac::server::TowerTolerance ttol{scfg.towerHitMarginCm,  scfg.towerLaunchLagMs, scfg.towerLaunchWindowMs,
                                           scfg.towerLaunchStepMs, scfg.towerOthersCm,    scfg.towerTraceGapMs};
  const sarac::server::ShipInfo* tsi = srv->mines().ship(c3.shipType);
  sarac::server::TowerEnv tenv;
  tenv.launch = [&](int refinery, int pk, int upgrades, const Vec3& tg, sarac::torpedo_sim::Flight& flight, int& dmg) {
    return srv->gameData().towerLaunch(refinery, pk, upgrades, tg, flight, dmg);
  };
  tenv.probe = [&](const sarac::torpedo_sim::Flight& flight, Vec3 pts[10], bool obj[10], bool& ground) {
    return srv->gameData().torpedoProbe(flight, pts, obj, ground);
  };
  SubState spot = c3;
  bool found = false;
  for (int a = 0; a < 24 && tsi && !found; ++a)
    for (int heightCm : {900, 1500, 2500}) {
      const float x = float(t3.x) + std::sin(a * 0.2618f) * 5000.0f, z = float(t3.z) + std::cos(a * 0.2618f) * 5000.0f;
      const int32_t pos[3] = {wrapWorld(x), int32_t(srv->gameData().groundHeight(x, z)) + heightCm, wrapWorld(z)};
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
  bob.setOwnState(bobAway);
  spot.flags = SubState::Teleported;
  ada.setOwnState(spot);
  pump(
      [&] {
        return adaSession.state.pos[0] == spot.pos[0] && adaSession.state.pos[1] == spot.pos[1] &&
               bobSession.state.pos[0] == bobAway.pos[0];
      },
      2000);
  spot.flags = 0;
  ada.setOwnState(spot);
  const int sure0 = srv->towerSureHits(), forced0 = srv->towerHitsForced(), conf0 = srv->towerHitsConfirmed();
  const int booked0 = srv->envHitsBooked(), refused0 = srv->refusedEnvHits();
  // a report without a shot at her from that refinery / before any shot
  ada.send(encode(EnvHit{1, 1, DamageKind::Tower, 1, 45}), Delivery::Reliable);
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
    for (const auto& message : typed(0, from, MsgType::HitsTaken))
      if (auto hits = decodeHits(message, true); hits && hits->station == 0 && hits->entries.size() == 1 &&
                                                 hits->entries[0].kind == DamageKind::Tower &&
                                                 hits->entries[0].amount == 45)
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
  const inv::Items items0 = adaSession.items;
  // three shots of refinery 3 at her in the window (the first one before): at most three reports
  ada.send(encode(EnvHit{1, 3, DamageKind::Tower, 1, 99}), Delivery::Reliable);
  for (int i = 0; i < 4; ++i) ada.send(encode(EnvHit{1, 3, DamageKind::Tower, 1, 45}), Delivery::Reliable);
  pump([&] { return srv->towerHitsConfirmed() == conf0 + 1 && srv->refusedEnvHits() == refused0 + 3; }, 6000);
  pump([&] { return false; }, 2200);  // no forced hit after the report
  std::printf("  tower flight: place %d, sure %d, forced %d, confirmed %d, booked %d, refused %d\n", int(found),
              srv->towerSureHits() - sure0, srv->towerHitsForced() - forced0, srv->towerHitsConfirmed() - conf0,
              srv->envHitsBooked() - booked0, srv->refusedEnvHits() - refused0);
  towerSim = CK(found) && CK(shot1) && CK(delivered) && CK(shot2) && CK(srv->towerSureHits() == sure0 + 2) &&
             CK(srv->towerHitsForced() == forced0 + 1) && CK(srv->towerHitsConfirmed() == conf0 + 1) &&
             CK(srv->envHitsBooked() == booked0 + 3) && CK(srv->refusedEnvHits() == refused0 + 3) &&
             CK(!(adaSession.items == items0));
  const_cast<RefineryPlace&>(t3).upgrades = ups0;
  ada.setOwnState(at3);
  bob.setOwnState(at3);
  pump([&] { return adaSession.state.pos[0] == at3.pos[0] && bobSession.state.pos[0] == at3.pos[0]; }, 2000);
}

// A292: a crash the server proves.
// given: an offline client ran at refineries until the server's rule proved a crash from two of its reports
// when:  Ada replays the three reports (a jump, then the pair) with their net times - silent, with forged
//        collision reports, honest, and too low
// then:  silent: the server delivers the damage (Hits from 0, type 10); forged (wrong type / zone, nothing):
//        refused; honest: booked at once and matched; too low: the rest booked on top (shortfall)
void refineryCrashProof(CargoSession& cargo, sarac::server::Server::Session& adaSession, sarac::net::SubState& at3,
                        sarac::net::SubState& c3, const auto& typed, bool& crashNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  Server::Session& bobSession = cargo.bobSession;
  const sarac::server::Config& scfg = srv->config();
  SubState trip[3];
  int clientDmg = 0, bound = 0;
  soakCrashTrip(*vfs, *srv, c3.shipType, trip, bound, clientDmg);
  // Bob far away, Ada replays; the server's net time is `now`
  SubState bobAway = at3;
  bobAway.pos[0] = wrapWorld(float(at3.pos[0]) + 40000.0f);
  bobAway.flags = SubState::Teleported;
  bob.setOwnState(bobAway);
  pump([&] { return bobSession.state.pos[0] == bobAway.pos[0]; }, 2000);
  ada.clearOwnState();
  pump([&] { return false; }, 50);
  // the jump to the first report through her client (the server's jump rules), then the pair directly
  auto replay = [&]() {
    SubState jump = trip[0];
    jump.shipType = c3.shipType;
    jump.flags |= SubState::Teleported;
    ada.setOwnState(jump);
    pump([&] { return adaSession.state.pos[0] == jump.pos[0] && adaSession.state.pos[2] == jump.pos[2]; }, 3000);
    ada.clearOwnState();
    // her last own report may carry a later net time (the client's clock estimate) and the server takes one
    // report per kMinReportMs: wait a little
    pump([&] { return now > adaSession.state.netTime + 300; }, 3000);
    for (int k = 1; k < 3; ++k) {
      if (k > 1) pump([&] { return false; }, int(trip[k].netTime - trip[k - 1].netTime));
      SubState report = trip[k];
      report.netTime = now;
      report.shipType = c3.shipType;
      ada.send(encode(report), Delivery::Unreliable);
      pump([&] { return adaSession.state.netTime == report.netTime; }, 500);
    }
  };
  // the server's bound uses her own top speed (not the offline client's): 1..the client's damage
  int servedAmount = 0;
  auto crashHitIn = [&](size_t from, int) {
    for (const auto& message : typed(0, from, MsgType::HitsTaken))
      if (auto hits = decodeHits(message, true); hits && hits->station == 0 && hits->entries.size() == 1 &&
                                                 hits->entries[0].kind == DamageKind::Collision &&
                                                 hits->entries[0].amount >= 1) {
        servedAmount = hits->entries[0].amount;
        return true;
      }
    return false;
  };
  const int proven0 = srv->crashesProven(), forced0 = srv->crashesForced(), conf0 = srv->crashesConfirmed(),
            short0 = srv->crashShortfalls(), refused0 = srv->refusedEnvHits();
  // 1: silent -> delivered after EnvHitAckMs
  size_t ka = inbox[0].size();
  if (bound > 0) replay();
  const bool proven1 = srv->crashesProven() == proven0 + 1;
  pump([&] { return srv->crashesForced() == forced0 + 1 && crashHitIn(ka, bound); }, scfg.envHitAckMs + 3000);
  const bool delivered = crashHitIn(ka, bound);
  // forged: wrong type, wrong zone, nothing - refused
  ada.send(encode(EnvHit{2, 0, DamageKind::Tower, 1, 5}), Delivery::Reliable);
  ada.send(encode(EnvHit{4, 0, DamageKind::Collision, 1, 5}), Delivery::Reliable);
  ada.send(encode(EnvHit{2, 0, DamageKind::Collision, 1, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedEnvHits() == refused0 + 3; }, 2000);
  // 2: honest (the client's own damage, at least the bound) reported before the pair -> matched
  pump([&] { return false; }, 1500);
  ada.send(encode(EnvHit{2, 0, DamageKind::Collision, 1, uint8_t(std::max(clientDmg, bound))}), Delivery::Reliable);
  pump([&] { return false; }, 30);
  ka = inbox[0].size();
  replay();
  pump([&] { return false; }, scfg.envHitAckMs + 500);
  const bool honest =
      srv->crashesConfirmed() == conf0 + 1 && srv->crashesForced() == forced0 + 1 && !crashHitIn(ka, bound);
  // 3: reported too low -> the rest booked on top
  pump([&] { return false; }, 1500);
  const bool lowPossible = bound > 1;
  if (lowPossible) {
    ada.send(encode(EnvHit{2, 0, DamageKind::Collision, 1, 1}), Delivery::Reliable);
    pump([&] { return false; }, 30);
    replay();
    pump([&] { return srv->crashShortfalls() == short0 + 1; }, 1000);
  }
  std::printf(
      "  crash: bound %d / server %d, client %d, proven %d, forced %d, confirmed %d, too little %d, "
      "refused %d\n",
      bound, servedAmount, clientDmg, srv->crashesProven() - proven0, srv->crashesForced() - forced0,
      srv->crashesConfirmed() - conf0, srv->crashShortfalls() - short0, srv->refusedEnvHits() - refused0);
  crashNet = CK(bound > 0) && CK(clientDmg >= bound) && CK(proven1) && CK(delivered) && CK(servedAmount <= clientDmg) &&
             CK(srv->refusedEnvHits() == refused0 + 3) && CK(honest) &&
             CK(!lowPossible || srv->crashShortfalls() == short0 + 1);
  ada.setOwnState(at3);
  bob.setOwnState(at3);
  SubState back = at3;
  back.flags = SubState::Teleported;
  ada.setOwnState(back);
  bob.setOwnState(back);
  pump([&] { return adaSession.state.pos[0] == at3.pos[0] && bobSession.state.pos[0] == at3.pos[0]; }, 2000);
}

// A261: the server's towers and the refinery's own messages.
// given: Bob's refinery 3 with torpedo towers, Ada near it
// when:  the towers fire, a tower is shot down, the owner names the refinery, asks for upgrade prices and
//        collects the bonus
// then:  towers fire by the server's decision (0x5F), tower kills are checked (0x8D), name (0x7C/0xA3),
//        upgrade prices (0x83), the bonus (0x25 kind 3) and 0x71 follow the server's own values
void refineryTowerFire(CargoSession& cargo, sarac::net::SubState& c3, bool& stockNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  Server::Session& bobSession = cargo.bobSession;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  auto& rbm = const_cast<sarac::server::RefineryBoard&>(rb);
  auto& rf3 = const_cast<sarac::Refinery&>(rb.refinery(3));
  Server::Session& adaSession = sess(adaStation);
  auto fires = [&](size_t who, size_t from) {
    std::vector<TowerFire> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::TowerFire)
        if (auto fire = decodeTowerFire(inbox[who][i]); fire && fire->refinery == 3) result.push_back(*fire);
    return result;
  };
  auto typed = [&](size_t who, size_t from, MsgType type) {
    std::vector<std::vector<uint8_t>> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == type) result.push_back(inbox[who][i]);
    return result;
  };
  int k3 = -1;
  for (int j = 0; j < int(rf3.places.size()) && k3 < 0; ++j)
    if (rf3.places[size_t(j)].torpedo && !rf3.places[size_t(j)].level) k3 = j;
  const int oc = rb.owner(3).city;
  const int adaCity0 = adaSession.player.city, adaFlags0 = adaSession.player.cityFlags;
  SubState at3 = c3;
  at3.flags = SubState::Teleported;
  ada.setOwnState(at3);
  bob.setOwnState(at3);
  pump(
      [&] {
        return adaSession.state.pos[0] == at3.pos[0] && !adaSession.destroyed && bobSession.state.pos[0] == at3.pos[0];
      },
      2000);
  rbm.setTower(3, k3, 0, bobSession.player.index, 0x24);
  const RefineryPlace& t3 = rf3.places[size_t(k3)];
  // a friend of the owner's city (or of nobody's city) and the owner himself are not shot at
  adaSession.player.city = oc >= 1 && oc <= 4 ? oc : 1;
  adaSession.player.cityFlags = 0;
  const int shots0 = srv->towerShotsFired();
  const size_t fa0 = inbox[0].size();
  now += 9000;
  pump([&] { return false; }, 300);
  const bool friendly = k3 >= 0 && t3.level == 1 && t3.ammo == srv->refineryRules().towerShots &&
                        fires(0, fa0).empty() && fires(1, fa0 < inbox[1].size() ? inbox[1].size() : 0).empty();
  (void)shots0;
  // hostile: banned from the owner's city (or a pirate when the refinery has no main city)
  if (oc >= 1 && oc <= 4) {
    adaSession.player.city = oc % 4 + 1;
    adaSession.player.cityFlags = 1 << (oc - 1);
  } else {
    adaSession.player.city = 5;
  }
  const size_t fa1 = inbox[0].size(), fb1 = inbox[1].size();
  now += 9000;
  pump([&] { return !fires(0, fa1).empty() && !fires(1, fb1).empty(); }, 2000);
  const auto f1 = fires(0, fa1), g1 = fires(1, fb1);
  const bool fired = f1.size() == 1 && f1[0].target == adaStation && f1[0].place == k3 && f1[0].upgrades == 0x24 &&
                     f1[0].last == 0 && g1.size() == 1 && t3.ammo == srv->refineryRules().towerShots - 1;
  // the shots left are stored (restart)
  sarac::server::RefineryBoard b2 = rb;
  b2.fireTower(3, k3);
  b2.fireTower(3, k3);
  const bool ammoStored = sarac::server::loadRefineries(*db, b2) && b2.refinery(3).places[size_t(k3)].ammo == t3.ammo &&
                          b2.refinery(3).places[size_t(k3)].upgrades == 0x24;
  // within TowerShotSeconds no second shot
  const size_t fa2 = inbox[0].size();
  now += 1000;
  pump([&] { return false; }, 200);
  const bool paced = fires(0, fa2).empty();
  bool towerSim = false;
  refineryTowerTorpedo(cargo, adaSession, at3, c3, fires, k3, t3, typed, towerSim);
  bool crashNet = false;
  refineryCrashProof(cargo, adaSession, at3, c3, typed, crashNet);
  // tower kill: forged before the destruction, from a refinery that did not shoot, twice -> refused
  const int tk0 = srv->towerKills(), rtk0 = srv->refusedTowerKills();
  const long long bobScore0 = bobSession.player.score;
  const int bobKills0 = bobSession.player.kills;
  ada.send(encode(TowerKill{3, 0}), Delivery::Reliable);
  pump([&] { return srv->refusedTowerKills() == rtk0 + 1; }, 2000);
  const size_t kb = inbox[1].size();
  ada.send(encode(destroyedReport(0, DamageKind::Tower)), Delivery::Reliable);
  pump([&] { return adaSession.destroyed; }, 2000);
  ada.send(encode(TowerKill{1, 0}), Delivery::Reliable);
  ada.send(encode(TowerKill{3, 0}), Delivery::Reliable);
  ada.send(encode(TowerKill{3, 0}), Delivery::Reliable);
  pump(
      [&] {
        return srv->towerKills() == tk0 + 1 && srv->refusedTowerKills() == rtk0 + 3 &&
               !typed(1, kb, MsgType::TowerKill).empty();
      },
      2000);
  const bool towerKill = srv->towerKills() == tk0 + 1 && srv->refusedTowerKills() == rtk0 + 3 &&
                         typed(1, kb, MsgType::TowerKill).size() == 1 && bobSession.player.kills == bobKills0 + 1 &&
                         bobSession.player.score >= bobScore0;
  ada.setOwnState(at3);  // respawn
  pump([&] { return !adaSession.destroyed && adaSession.hasState; }, 2000);
  // the last shot removes the tower for everybody
  const_cast<RefineryPlace&>(t3).ammo = 1;
  const size_t fa3 = inbox[0].size();
  now += 9000;
  pump([&] { return !fires(0, fa3).empty(); }, 2000);
  const auto f3 = fires(0, fa3);
  const bool lastShot = f3.size() == 1 && f3[0].last == 1 && t3.level == 0 && t3.ammo == 0 && t3.upgrades == 0;
  adaSession.player.city = adaCity0;
  adaSession.player.cityFlags = adaFlags0;
  // the name: Ada not the owner (2), a name in use (1, any case), a control character (1), Bob's name (0)
  const int rn0 = srv->refusedNames();
  const size_t na = inbox[0].size(), nb = inbox[1].size();
  ada.send(encode(RefineryName{3, 0, "Sonne"}), Delivery::Reliable);
  bob.send(encode(RefineryName{3, 0, "  Sonne"}), Delivery::Reliable);
  bob.send(encode(RefineryName{1, 0, "sONNE"}), Delivery::Reliable);
  bob.send(encode(RefineryName{1, 0, std::string("Mo\x01nd")}), Delivery::Reliable);
  pump([&] { return typed(1, nb, MsgType::RefineryName).size() == 3 && !typed(0, na, MsgType::RefineryName).empty(); },
       2000);
  std::vector<uint8_t> ans;
  for (const auto& message : typed(1, nb, MsgType::RefineryName)) ans.push_back(decodeRefineryName(message)->result);
  const auto aa = typed(0, na, MsgType::RefineryName);
  pump(
      [&] {
        for (const auto& message : typed(0, na, MsgType::RefineryState))
          if (auto st = decodeRefineryState(message); st && st->refinery == 3 && st->refName == "Sonne") return true;
        return false;
      },
      2000);
  bool seen = false;
  for (const auto& message : typed(0, na, MsgType::RefineryState))
    if (auto st = decodeRefineryState(message); st && st->refinery == 3 && st->refName == "Sonne") seen = true;
  sarac::server::RefineryBoard b3 = rb;
  b3.setRefName(3, "x");
  const bool reloaded3 = sarac::server::loadRefineries(*db, b3);
  const bool named = ans == std::vector<uint8_t>{0, 1, 1} && aa.size() == 1 && decodeRefineryName(aa[0])->result == 2 &&
                     rb.owner(3).refName == "Sonne" && rb.owner(1).refName.empty() && seen &&
                     srv->refusedNames() == rn0 + 3 && reloaded3 && b3.owner(3).refName == "Sonne";
  // upgrade prices: Ada refused, Bob below level 5 refused, at level 5 stored, echoed and kept
  const int ru0 = srv->refusedUpgradePrices();
  RefineryUpgradePrices up;
  up.refinery = 3;
  up.prices = {200, 210, 300, 800, 400, 450};
  ada.send(encode(up), Delivery::Reliable);
  bob.send(encode(up), Delivery::Reliable);
  pump([&] { return srv->refusedUpgradePrices() == ru0 + 2; }, 2000);
  const bool unchanged = rb.owner(3).upgradePrices == srv->cityEconomy().params.upgradePrices;
  std::vector<int> raised;
  for (int lv = rf3.level() + 1, j = 0; lv <= 5 && j < int(rf3.places.size()); ++j)
    if (!rf3.places[size_t(j)].torpedo && !rf3.places[size_t(j)].level) {
      rf3.places[size_t(j)].level = lv++;
      raised.push_back(j);
    }
  const size_t ub = inbox[1].size();
  bob.send(encode(up), Delivery::Reliable);
  pump([&] { return !typed(1, ub, MsgType::RefineryUpgradePrices).empty(); }, 2000);
  const auto ue = typed(1, ub, MsgType::RefineryUpgradePrices);
  sarac::server::RefineryBoard b4 = rb;
  b4.setUpgradePrices(3, {});
  const bool reloaded = sarac::server::loadRefineries(*db, b4);
  const bool prices = rf3.level() == 5 && unchanged && reloaded && srv->refusedUpgradePrices() == ru0 + 2 &&
                      !ue.empty() && decodeRefineryUpgradePrices(ue.back())->prices == up.prices &&
                      rb.owner(3).upgradePrices == std::array<int, 6>{200, 210, 300, 800, 400, 450} &&
                      b4.owner(3).upgradePrices == rb.owner(3).upgradePrices;
  for (int place : raised) rf3.places[size_t(place)].level = 0;
  // a piece with level 1 installed costs the customer price_1 x base_1 more (FUN_0042a000 / FUN_0042a040)
  bool surcharge = false;
  for (const CatalogItem& ci : srv->gameData().catalog().items)
    if (!surcharge && ci.upgradeBase[0] > 0 && buyPrice(ci, false) > 0) {
      const RefineryOrder productOrder{ci.id, 1, 1};
      const std::array<int, 6> pr{200, 0, 0, 0, 0, 0};
      surcharge = reftrade::piecePrice(srv->gameData().catalog(), productOrder, 0, &pr) ==
                  reftrade::piecePrice(srv->gameData().catalog(), productOrder, 0, nullptr) + 200L * ci.upgradeBase[0];
    }
  // refinery bonus: one day for the online players of each city by its share of refineries, stored
  const auto& pp = srv->cityEconomy().params;
  int sum = 0;
  for (int c = 1; c <= 4; ++c) sum += rb.cityCount(c);
  const int bc = bobSession.player.city;
  const long long expect =
      sum > 0 && bc >= 1 && bc <= 4 ? std::llround(double(pp.refineryBonus) * 100.0 * rb.cityCount(bc) / sum) : 0;
  const int bacc = bobSession.player.account, aacc = adaSession.player.account;
  const size_t mb = inbox[1].size();
  srv->debugRefineryBonus(netWall);
  pump([&] { return !typed(1, mb, MsgType::Money).empty(); }, 2000);
  adaSession.player.account = aacc;  // her bonus is not part of the account checks below
  std::optional<Money> bm;
  for (const auto& message : typed(1, mb, MsgType::Money)) bm = decodeMoney(message);
  bool rowStored = false;
  for (const auto& row : sarac::server::loadRefineryBonus(*db))
    rowStored = rowStored || (row.city == bc && row.amount == expect && row.time >= netWall);
  const bool bonus = expect > 0 && bm && bm->kind == 3 && bm->amount == expect &&
                     bobSession.player.account == bacc + expect && rowStored;
  // 0x71: all missions of the cities again
  int missions = 0;
  for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
    for (const auto& mission : srv->cityEconomy().city(c).missions) missions += mission.ware != 0;
  const size_t ma = inbox[0].size();
  ada.send(encodeMissionsRequest(), Delivery::Reliable);
  pump([&] { return int(typed(0, ma, MsgType::CityMission).size()) >= missions && (missions || true); }, 300);
  const bool missionsAgain = int(typed(0, ma, MsgType::CityMission).size()) == missions;
  std::printf(
      "  towers/names (235): friendly %d, shot %d, stored %d, tick %d, shot down %d, last %d, "
      "name %d, prices %d, markup %d, bonus %d (%lld), missions %d (%d)\n",
      friendly, fired, ammoStored, paced, towerKill, lastShot, named, prices, surcharge, bonus, expect, missionsAgain,
      missions);
  stockNet = stockNet && CK(friendly) && CK(fired) && CK(ammoStored) && CK(paced) && CK(towerSim) && CK(crashNet) &&
             CK(towerKill) && CK(lastShot) && CK(named) && CK(prices) && CK(surcharge) && CK(bonus) &&
             CK(missionsAgain);
}

// A256: stock and customers of a refinery.
// given: Bob's refinery 3 (level 1 active after 10 s), Ada with a good
// when:  they sell, visit, set regulators, put cargo, get containers and ask for the stock (also from afar, at a
//        free refinery and beyond the refinery account)
// then:  a sale without docking, a visit at a free refinery, a sale beyond the account, Ada's regulators, Bob's
//        put from afar, Ada's put and Ada's stock request are refused; the server repeats the actions on its
//        cargo copy; then the factory, the transports and the towers (the functions above)
void refineryStock(CargoSession& cargo, bool& stockNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  auto& gd = cargo.gd;
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  Server::Session& bobSession = cargo.bobSession;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  netWall = 1000030;
  Server::Session& adaSession = sess(adaStation);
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
  const int bayA = vi ? bayFor(adaSession.player.saracType, -1) : -1,
            bayB = vi ? bayFor(bobSession.player.saracType, -1) : -1;
  const int fill = vi ? vi->fillMax : 0;
  const inv::Items adaItems0 = adaSession.items;  // restored below (the logout test checks her inventory)
  const int adaAccount0 = adaSession.player.account;
  adaSession.items = {inv::Item{bayA, veg, 0, fill, -1, 0, 0, 0}};
  adaSession.player.account = 1000;
  auto infos = [&](size_t from) {
    std::vector<RefinerySellInfo> result;
    for (size_t i = from; i < inbox[0].size(); ++i)
      if (peekType(inbox[0][i]) == MsgType::RefinerySellInfo) result.push_back(*decodeRefinerySellInfo(inbox[0][i]));
    return result;
  };
  auto stocks = [&](size_t who, size_t from) {
    std::vector<RefineryStock> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::RefineryStock) result.push_back(*decodeRefineryStock(inbox[who][i]));
    return result;
  };
  const Refinery& rf3 = rb.refinery(3);
  ada.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);  // not docked
  ada.send(encode(RefineryVisit{0, 1}), Delivery::Reliable);  // refinery 0 is free again
  pump([&] { return srv->refusedRefinery() == rs0 + 2; }, 2000);
  SubState c3;
  c3.flags = SubState::Teleported;
  c3.pos[0] = wrapWorld(float(rf3.x));
  c3.pos[2] = wrapWorld(float(rf3.z));
  ada.setOwnState(c3);
  bob.setOwnState(c3);
  pump(
      [&] {
        return adaSession.state.pos[0] == c3.pos[0] && bobSession.state.pos[0] == c3.pos[0] &&
               adaSession.state.pos[2] == c3.pos[2];
      },
      2000);
  size_t ia = inbox[0].size();
  ada.send(encode(RefineryVisit{3, 1}), Delivery::Reliable);
  pump([&] { return !infos(ia).empty(); }, 2000);
  const auto in1 = infos(ia);
  const bool docked =
      adaSession.visiting == 3 && !in1.empty() && in1.back().cityOwned == 0 && rf3.activeLevel(netWall) >= 1;
  const int64_t acc0 = rb.owner(3).account;
  if (acc0 == 0) {  // the refinery account cannot pay: refused (-2)
    ada.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
    pump([&] { return srv->refusedRefinery() == rs0 + 3; }, 2000);
  }
  const bool noMoney = acc0 != 0 || srv->refusedRefinery() == rs0 + 3;
  bobSession.player.account = 100000;
  bob.send(encode(RefineryAccount{3, 0, 50000}), Delivery::Reliable);
  bob.send(encode(RefineryRegulators{3, {10, 20, 30, 40}}), Delivery::Reliable);
  ada.send(encode(RefineryRegulators{3, {-100, -100, -100, -100}}), Delivery::Reliable);  // not hers
  pump([&] { return srv->refusedRefinery() == rs0 + 4 && rb.owner(3).regulators[0] == 10; }, 2000);
  const int64_t acc1 = rb.owner(3).account;
  ia = inbox[0].size();
  size_t ib = inbox[1].size();
  ada.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
  pump(
      [&] {
        return adaSession.items.empty() && !stocks(1, ib).empty() && !infos(ia).empty() && infos(ia).back().total;
      },
      2000);
  const int price = vi ? [&] {  // A279: with Ada's price table and missions
    ScopedEconomy economy(srv->clientPrices(adaSession));
    ScopedMissions ms(srv->clientMissions(adaSession));
    return int(long(sellPrice(*vi, fill)) * 110 * 0.01);
  }()
                       : -1;
  const auto in2 = infos(ia);
  const bool sold = adaSession.items.empty() && adaSession.player.account == 1000 + price &&
                    rb.owner(3).account == acc1 - price && rb.stockOf(3).totalUnits() == fill / 2 && !in2.empty() &&
                    in2.back().total == fill / 2 && in2.back().regulators[0] == 10 && !stocks(1, ib).empty() &&
                    stocks(1, ib).back().total == fill / 2;
  // Bob puts from his cargo at the refinery (from afar refused), Ada may not put into his
  bobSession.items = {inv::Item{bayB, veg, 0, fill, -1, 0, 0, 0}};
  SubState far = c3;
  far.pos[0] = wrapWorld(float(rf3.x) + 60000.0f);
  bob.setOwnState(far);
  pump([&] { return bobSession.state.pos[0] == far.pos[0]; }, 2000);
  bob.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
  ada.send(encode(RefineryGoods{3, 0, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rs0 + 6; }, 2000);
  bob.setOwnState(c3);
  pump([&] { return bobSession.state.pos[0] == c3.pos[0]; }, 2000);
  ib = inbox[1].size();
  bob.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
  pump([&] { return bobSession.items.empty() && !stocks(1, ib).empty(); }, 2000);
  const bool put = bobSession.items.empty() && rb.stockOf(3).totalUnits() == fill && stocks(1, ib).back().total == fill;
  // get: a packed container of the stock at an empty field
  bob.send(encode(RefineryGoods{3, 1, 0, 0, uint16_t(veg), int16_t(bayB)}), Delivery::Reliable);
  pump([&] { return !bobSession.items.empty(); }, 2000);
  const bool got = bobSession.items.size() == 1 && bobSession.items[0].id == veg && bobSession.items[0].packed == 1 &&
                   rb.stockOf(3).totalUnits() == fill - std::min(fill, vi ? vi->fillMax : 0);
  // stock request: Ada refused, Bob answered
  RefineryStock request;
  request.refinery = 3;
  request.request = true;
  ib = inbox[1].size();
  ada.send(encode(request), Delivery::Reliable);
  bob.send(encode(request), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rs0 + 7 && !stocks(1, ib).empty(); }, 2000);
  const bool asked =
      srv->refusedRefinery() == rs0 + 7 && !stocks(1, ib).empty() && stocks(1, ib).back().regulators[3] == 40;
  ada.send(encode(RefineryVisit{3, 0}), Delivery::Reliable);
  pump([&] { return adaSession.visiting == -1; }, 2000);
  std::printf(
      "  store: docked %d, account %d, sale %d (price %d), put %d, take %d, stock %d, "
      "refused %d\n",
      docked, noMoney, sold, price, put, got, asked, srv->refusedRefinery() - rs0);
  stockNet = CK(veg >= 0) && CK(bayA >= 0) && CK(bayB >= 0) && CK(docked) && CK(noMoney) && CK(sold) && CK(put) &&
             CK(got) && CK(asked) && CK(adaSession.visiting == -1);
  refineryFactory(cargo, adaSession, bayA, bayB, c3, fill, ib, rf3, veg, stockNet);
  refineryTransports(cargo, c3, veg, stockNet);
  refineryTowerFire(cargo, c3, stockNet);
  netWall = 1000000;
  ada.setOwnState(far);  // back out of reach for the tests below
  bob.setOwnState(far);
  pump([&] { return adaSession.state.pos[0] == far.pos[0] && bobSession.state.pos[0] == far.pos[0]; }, 2000);
  bobSession.items.clear();
  adaSession.items = adaItems0;
  adaSession.player.account = adaAccount0;
}

// A255: owner actions and the mailbox of a refinery.
// given: Bob owns refinery 3, Ada does not
// when:  Ada acts as owner, Bob sells below level 4, both post (from afar and at the refinery), read the mailbox
//        and report with a forged line
// then:  Ada's actions, the sale below level 4, the post from afar, Ada's reading and the forged report are
//        refused; Bob's mailbox follows (0x63)
void refineryMailbox(CargoSession& cargo, std::vector<int>& owned, const auto& states, bool& mailNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& srv = cargo.rig.srv;
  auto& inbox = cargo.rig.inbox;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  Server::Session& bobSession = cargo.bobSession;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  Server::Session& adaSession = sess(adaStation);
  auto boxes3 = [&](size_t who, size_t from) {
    std::vector<RefineryMailbox> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::RefineryMailbox) result.push_back(*decodeRefineryMailbox(inbox[who][i]));
    return result;
  };
  const int rm = srv->refusedRefinery();
  size_t ma3 = inbox[0].size(), mb3 = inbox[1].size();
  bob.send(encode(RefineryOwnerAction{3, 1, 1}), Delivery::Reliable);  // automatic transport on
  ada.send(encode(RefineryOwnerAction{3, 1, 0}), Delivery::Reliable);  // not hers
  bob.send(encode(RefineryOwnerAction{3, 0, 0}), Delivery::Reliable);  // sale: level 1 only (needs > 3)
  ada.send(encode(RefineryOwnerAction{3, 0, 0}), Delivery::Reliable);  // not hers
  pump([&] { return srv->refusedRefinery() == rm + 3 && rb.owner(3).autoTransport; }, 2000);
  pump(
      [&] {
        const auto bobStates = states(1, mb3), adaStates = states(0, ma3);
        return !bobStates.empty() && bobStates.back().autoTransport == 1 && !adaStates.empty();
      },
      2000);
  const auto sb3 = states(1, mb3), sa3 = states(0, ma3);
  const bool actions = rb.owner(3).autoTransport && rb.owner(3).player == bobSession.player.index && !sb3.empty() &&
                       sb3.back().autoTransport == 1 && !sa3.empty() && sa3.back().autoTransport == 0 &&
                       srv->refusedRefinery() == rm + 3;
  // Ada posts from afar (refused), then at the refinery: Bob's mailbox follows (0x63)
  ada.send(encode(RefineryPost{3, "aus der Ferne"}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rm + 4; }, 2000);
  const RefineryPlace& p3 = rb.refinery(3).places[size_t(owned[2])];
  SubState a3;
  a3.flags = SubState::Teleported;
  a3.pos[0] = wrapWorld(float(p3.x));
  a3.pos[2] = wrapWorld(float(p3.z));
  ada.setOwnState(a3);
  pump([&] { return adaSession.state.pos[0] == a3.pos[0] && adaSession.state.pos[2] == a3.pos[2]; }, 2000);
  adaSession.lastPostMs = INT64_MIN;
  mb3 = inbox[1].size();
  ada.send(encode(RefineryPost{3, std::string("Guten\x01 Tag")}), Delivery::Reliable);
  pump([&] { return !boxes3(1, mb3).empty(); }, 2000);
  const auto bx = boxes3(1, mb3);
  const bool posted = rb.mailbox(3).size() == 1 && rb.mailbox(3)[0].name == "Ada" &&
                      rb.mailbox(3)[0].text == "Guten Tag" && !bx.empty() && bx.back().lines.size() == 1;
  // reading: Ada refused, Bob gets it
  RefineryMailbox request;
  request.refinery = 3;
  request.request = true;
  ma3 = inbox[0].size();
  mb3 = inbox[1].size();
  ada.send(encode(request), Delivery::Reliable);
  bob.send(encode(request), Delivery::Reliable);
  pump([&] { return !boxes3(1, mb3).empty() && srv->refusedRefinery() == rm + 5; }, 2000);
  const bool read = !boxes3(1, mb3).empty() && boxes3(0, ma3).empty();
  // report: a forged time refused, the real one written
  const int rw = srv->reportsWritten();
  bob.send(encode(RefineryReport{3, "Spam", {rb.mailbox(3)[0].time + 1}}), Delivery::Reliable);
  bob.send(encode(RefineryReport{3, "Spam", {rb.mailbox(3)[0].time}}), Delivery::Reliable);
  pump([&] { return srv->reportsWritten() == rw + 1 && srv->refusedRefinery() == rm + 6; }, 2000);
  const bool reported = srv->reportsWritten() == rw + 1 && srv->refusedRefinery() == rm + 6;
  std::printf("  mailbox: actions %d, message %d, read %d, report %d\n", actions, posted, read, reported);
  mailNet = CK(actions) && CK(posted) && CK(read) && CK(reported);
}

// A253: the refinery account.
// given: Bob owns refineries with money on their accounts
// when:  Ada books on his account, Bob deposits (more than his credits, below 0, right), Bob is destroyed and
//        leaves, Ada destroys his refinery, Bob logs in again
// then:  only the owner may book, a deposit only from the server's credits, never below 0; the loss brings the
//        account to the owner (online in the session, offline in the database); his beacon keeps the server's
//        points (A275); the login brings the bonus of his city since his exit
void refineryAccount(CargoSession& cargo, std::vector<int>& owned, const auto& states, bool& account) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& cl = cargo.rig.cl;
  auto& ts2 = cargo.rig.ts;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  auto& cfg = cargo.cfg;
  sarac::net::Client& ada = cargo.ada;
  sarac::net::Client& bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation;
  const uint16_t bobStation = cargo.bobStation;
  Server::Session& bobSession = cargo.bobSession;
  SubState& bobState = cargo.bobState;
  auto& sess = cargo.sess;
  const auto& rb = srv->refineries();
  Server::Session& adaSession = sess(adaStation);
  auto accAns = [&](size_t who, size_t from) {
    std::vector<RefineryAccount> result;
    for (size_t i = from; i < inbox[who].size(); ++i)
      if (peekType(inbox[who][i]) == MsgType::RefineryAccount) result.push_back(*decodeRefineryAccount(inbox[who][i]));
    return result;
  };
  const int rr = srv->refusedRefinery();
  bobSession.player.account = 5000;
  size_t ma2 = inbox[0].size(), mb2 = inbox[1].size();
  ada.send(encode(RefineryAccount{1, 0, 100}), Delivery::Reliable);  // not hers
  bob.send(encode(RefineryAccount{1, 0, 6000}), Delivery::Reliable);  // more than his credits
  bob.send(encode(RefineryAccount{1, 0, 3000}), Delivery::Reliable);  // deposit
  bob.send(encode(RefineryAccount{1, 0, -4000}), Delivery::Reliable);  // below 0
  pump([&] { return accAns(1, mb2).size() == 3 && accAns(0, ma2).size() == 1; }, 2000);
  const auto ab = accAns(1, mb2);
  const bool booked = ab.size() == 3 && ab[0].kind == 2 && ab[1].kind == 1 && ab[1].amount == 3000 && ab[2].kind == 2 &&
                      accAns(0, ma2).size() == 1 && accAns(0, ma2)[0].kind == 2 && rb.owner(1).account == 3000 &&
                      bobSession.player.account == 2000 && srv->refusedRefinery() == rr + 3;
  pump(
      [&] {
        const auto seen = states(1, mb2);
        return !seen.empty() && seen.back().refinery == 1;
      },
      2000);
  const auto sb2 = states(1, mb2), sa2 = states(0, ma2);
  const bool shown = !sb2.empty() && sb2.back().account == 3000 && !sa2.empty() && sa2.back().account == 0;
  // the loss while online: +3000 to his credits
  const RefineryPlace& p1 = rb.refinery(1).places[size_t(owned[0])];
  bobState.flags = SubState::Teleported;
  bobState.pos[0] = wrapWorld(float(p1.x));
  bobState.pos[2] = wrapWorld(float(p1.z));
  bob.setOwnState(bobState);
  pump([&] { return bobSession.state.pos[0] == bobState.pos[0]; }, 2000);
  bobSession.lastShotMs = now;
  for (int h = 0; h < 3; ++h) bob.send(encode(RefineryDamage{1, uint8_t(owned[0]), 100}), Delivery::Reliable);
  pump([&] { return rb.owner(1).player == 0; }, 2000);
  const bool lostOnline = rb.owner(1).player == 0 && bobSession.player.account == 5000;
  // deposit 1000 into refinery 2, Bob leaves, Ada destroys its level 1: +1000 in the database
  bob.send(encode(RefineryAccount{2, 0, 1000}), Delivery::Reliable);
  pump([&] { return rb.owner(2).account == 1000; }, 2000);
  // A275: Bob destroyed (FUN_004be760(1)) - his beacon with the server's points (before the
  // penalty), home and CityFlags as a deposit for everybody
  bool dropped = false;
  {
    int beaconId = -1;
    for (const CatalogItem& it : srv->gameData().catalog().items)
      if (beaconId < 0 && sarac::cargo::isBeacon(it)) beaconId = it.id;
    const int dr0 = srv->beaconsDropped();
    const int score = bobSession.player.score, home = bobSession.player.city,
              flags = bobSession.player.cityFlags & 0x3F;
    bob.send(encode(Destroyed{0, CauseCrash, 0}), Delivery::Reliable);
    dropped = pump([&] { return srv->beaconsDropped() == dr0 + 1; }, 2000);
    bool found = false;
    for (const Deposits::Entry& entry : srv->deposits().all())
      found = found || (entry.item.id == beaconId && entry.item.damage == std::max(score, 0) &&
                        entry.item.packed == (home | flags << 8));
    std::printf("  beacon: dropped %d, values %d (%d)\n", dropped, found, score);
    dropped = CK(beaconId >= 0) && CK(dropped) && CK(found);
  }
  const uint32_t bobIndex = bobSession.player.index;
  bob.leave();
  pump([&] { return srv->station(bobStation) == nullptr; }, 2000);
  const RefineryPlace& p2 = rb.refinery(2).places[size_t(owned[1])];
  SubState as2;
  as2.flags = SubState::Teleported;
  as2.pos[0] = wrapWorld(float(p2.x));
  as2.pos[2] = wrapWorld(float(p2.z));
  ada.setOwnState(as2);
  pump([&] { return adaSession.state.pos[0] == as2.pos[0]; }, 2000);
  adaSession.lastShotMs = now;
  for (int h = 0; h < 3; ++h) ada.send(encode(RefineryDamage{2, uint8_t(owned[1]), 100}), Delivery::Reliable);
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
    const int aacc = sess(adaStation).player.account;
    srv->debugRefineryBonus(netWall);
    sess(adaStation).player.account = aacc;  // Ada online: not part of her account check below
    int64_t expect = 0;
    for (const auto& row : sarac::server::loadRefineryBonus(*db))
      if (row.city == bc && row.time > exitT) expect += row.amount;
    netWall += 10;
    ts2.push_back(createTransport());
    cl.push_back(std::make_unique<Client>(*ts2.back()));
    inbox.emplace_back();
    cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), "Bob", uint8_t(cfg.gameMode));
    const size_t me = cl.size() - 1;
    pump(
        [&] {
          for (const auto& message : inbox[me])
            if (peekType(message) == MsgType::Money && decodeMoney(message)->kind == 3) return true;
          return false;
        },
        3000);
    std::optional<Money> lb;
    for (const auto& message : inbox[me])
      if (peekType(message) == MsgType::Money && decodeMoney(message)->kind == 3) lb = decodeMoney(message);
    const auto rec2 = pst.byIndex(bobIndex);
    const bool loginBonus = expect > 0 && lb && lb->amount == expect && rec2 && rec2->account == rec->account + expect;
    std::printf("  Login-Bonus: %d (%lld)\n", loginBonus, (long long)expect);
    account = account && CK(loginBonus);
    cl.back()->leave();
    pump([&] { return false; }, 50);
  }
}

}  // namespace

void cargoRefineries(CargoSession& cargo, bool& refineryNet, bool& refineryScoreNet) {
  using namespace sarac::net;
  using namespace sarac::server;
  namespace inv = sarac::inv;
  auto& db = cargo.rig.db;
  auto& srv = cargo.rig.srv;
  auto& cl = cargo.rig.cl;
  auto& ts2 = cargo.rig.ts;
  auto& inbox = cargo.rig.inbox;
  auto& now = cargo.rig.now;
  auto& netWall = cargo.rig.wall;
  auto pump = [&](auto done, int limit) { return cargo.rig.pump(done, limit); };
  auto& cfg = cargo.cfg;
  auto& gd = cargo.gd;
  Client &ada = cargo.ada, &bob = cargo.bob;
  const uint16_t adaStation = cargo.adaStation, bobStation = cargo.bobStation;
  Server::Session& bobSession = cargo.bobSession;
  SubState& bobState = cargo.bobState;
  auto& sess = cargo.sess;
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
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 1, false}), Delivery::Reliable);  // arrival without launch
  pump([&] { return refusedBox(mark); }, 2000);
  const bool noLaunch = refusedBox(mark);
  mark = inbox[1].size();
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // far away (at the city)
  pump([&] { return refusedBox(mark); }, 2000);
  const bool far = refusedBox(mark);
  const RefineryPlace& pl = rb.refinery(0).places[size_t(k)];
  bobState.flags = SubState::Teleported;
  bobState.pos[0] = wrapWorld(float(pl.x));
  bobState.pos[1] = 0;
  bobState.pos[2] = wrapWorld(float(pl.z));
  bob.setOwnState(bobState);
  pump([&] { return bobSession.state.pos[0] == bobState.pos[0] && bobSession.state.pos[2] == bobState.pos[2]; }, 2000);
  mark = inbox[1].size();
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // no unit in the inventory
  pump([&] { return refusedBox(mark); }, 2000);
  const bool noItem = refusedBox(mark);
  inv::Item unit;
  unit.id = box1;
  unit.damage = 20000;
  bobSession.items.push_back(unit);
  mark = inbox[1].size();
  bob.send(encode(RefineryBox{0, uint8_t(k), 2, 0, false}), Delivery::Reliable);  // level 2 first (602)
  pump([&] { return refusedBox(mark); }, 2000);
  const bool order = refusedBox(mark);
  // A251: a moving SARAC cannot launch (text 140 "Du musst anhalten")
  bobState.flags = 0;
  bobState.vel[0] = 1000;
  bob.setOwnState(bobState);
  pump([&] { return bobSession.state.vel[0] == 1000; }, 2000);
  mark = inbox[1].size();
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // launch while moving
  pump([&] { return refusedBox(mark); }, 2000);
  const bool moving = CK(refusedBox(mark)) && CK(bobSession.boxFlights.empty());
  bobState.vel[0] = 0;
  bob.setOwnState(bobState);
  pump([&] { return bobSession.state.vel[0] == 0; }, 2000);
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // launch
  pump([&] { return bobSession.boxFlights.size() == 1; }, 2000);
  const bool launched =
      bobSession.boxFlights.size() == 1 &&
      bobSession.items.size() + 0 == size_t(std::count_if(bobSession.items.begin(), bobSession.items.end(),
                                                          [&](const inv::Item& i) { return i.id != box1; }));
  const size_t ma = inbox[0].size(), mb = inbox[1].size();
  // A276: points of the units come from the server (0xB at the setter, Level1 = 10000)
  const int lv1Set = srv->scoreTable().scoreByAction(0xB, 0), lv1Lost = srv->scoreTable().scoreByAction(0xD, 0);
  const int score0 = bobSession.player.score, rsc0 = srv->refineryScores();
  bob.send(encode(RefineryBox{0, uint8_t(k), 1, 1, false}), Delivery::Reliable);  // arrival
  pump([&] { return !states(0, ma).empty() && !states(1, mb).empty(); }, 2000);
  const auto sa0 = states(0, ma), sb0 = states(1, mb);
  pump([&] { return srv->refineryScores() == rsc0 + 1; }, 2000);
  const bool setPts = CK(lv1Set == 10000) && CK(bobSession.player.score == score0 + lv1Set);
  // forged unit events: refused, the score stays
  const int rq1 = srv->refusedScores();
  for (const ScoreEvent& e : {ScoreEvent{0xB, false, 0}, ScoreEvent{0xC, false, 4}, ScoreEvent{0xD, false, 1},
                              ScoreEvent{0xE, false, 0}})
    bob.send(encode(e), Delivery::Reliable);
  pump([&] { return srv->refusedScores() == rq1 + 4; }, 2000);
  const bool forgedUnit = CK(srv->refusedScores() == rq1 + 4) && CK(bobSession.player.score == score0 + lv1Set);
  const bool claimed = !sa0.empty() && !sb0.empty() && sb0.back().owner == 1 && sa0.back().owner == 2 &&
                       sa0.back().name == "Bob" && sb0.back().places[size_t(k)].level == 1 &&
                       sb0.back().places[size_t(k)].damage == 20000 && rb.owner(0).player == bobSession.player.index &&
                       bobSession.player.refineryCount == 1;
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
  bobSession.lastShotMs = now - 61000;
  bob.send(encode(RefineryDamage{0, uint8_t(k), 100}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rr0 + 5; }, 2000);
  bobSession.lastShotMs = now;
  bob.send(encode(RefineryDamage{0, uint8_t(k), 131}), Delivery::Reliable);
  pump([&] { return srv->refusedRefinery() == rr0 + 6; }, 2000);
  const bool hitRefused = srv->refusedRefinery() == rr0 + 6;
  for (int h = 0; h < 3; ++h) bob.send(encode(RefineryDamage{0, uint8_t(k), 100}), Delivery::Reliable);
  pump([&] { const auto v = states(0, ma); return !v.empty() && v.back().owner == 0; }, 2000);
  const auto sa1 = states(0, ma);
  const bool freed = rb.owner(0).player == 0 && rb.refinery(0).places[size_t(k)].level == 0 &&
                     bobSession.player.refineryCount == 0 && !sa1.empty() && sa1.back().owner == 0;
  // own refinery destroyed while homeless (city 0 after the expulsion above): FUN_004c3ce0(0, 1) -> 0xD
  pump([&] { return srv->refineryScores() == rsc0 + 2; }, 2000);
  const bool lostPts = CK(bobSession.player.city == 0) && CK(srv->refineryScores() == rsc0 + 2) &&
                       CK(bobSession.player.score == score0 + lv1Set + lv1Lost);
  refineryScoreNet = setPts && forgedUnit && lostPts;
  std::printf("  refinery: login %d, no launch %d, far %d, no unit %d, order %d, set %d, "
              "hit refused %d, free %d, refused %d\n", rlogin, noLaunch, far, noItem, order,
              claimed, hitRefused, freed, srv->refusedRefinery() - rr0);
  // war by supremacy - Bob (Passage) takes five refineries: with the fourth (half of the active ones
  // and more than 3) Passage is at war with Gabriel, Janus and Demeter (0x26 to all); losing one of five
  // leaves four: cease-fire (the original's test after the loss, A203)
  bobSession.player.city = 1;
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
    bobState.flags = SubState::Teleported;
    bobState.pos[0] = wrapWorld(float(q.x));
    bobState.pos[2] = wrapWorld(float(q.z));
    bob.setOwnState(bobState);
    pump([&] { return bobSession.state.pos[0] == bobState.pos[0] && bobSession.state.pos[2] == bobState.pos[2]; },
         2000);
    inv::Item u;
    u.id = box1;
    bobSession.items.push_back(u);
    bob.send(encode(RefineryBox{uint8_t(r), uint8_t(kk), 1, 0, false}), Delivery::Reliable);
    bob.send(encode(RefineryBox{uint8_t(r), uint8_t(kk), 1, 1, false}), Delivery::Reliable);
    pump([&] { return rb.owner(r).player == bobSession.player.index; }, 2000);
    return rb.owner(r).player == bobSession.player.index ? kk : -1;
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
  bobState.flags = SubState::Teleported;
  bobState.pos[0] = wrapWorld(float(lp.x));
  bobState.pos[2] = wrapWorld(float(lp.z));
  bob.setOwnState(bobState);
  pump([&] { return bobSession.state.pos[0] == bobState.pos[0]; }, 2000);
  bobSession.player.score = 100000;
  const int rsc5 = srv->refineryScores();
  bobSession.lastShotMs = now;
  for (int h = 0; h < 3; ++h) bob.send(encode(RefineryDamage{5, uint8_t(owned.back()), 100}), Delivery::Reliable);
  pump([&] { const auto v = warsOf(0, w5); return !v.empty() && !v.back().war[0][1]; }, 2000);
  const auto wp = warsOf(0, w5);
  const bool ceaseFire = rb.owner(5).player == 0 && !wp.empty() && !wp.back().war[0][1] && !wp.back().war[2][0] &&
                         !srv->cityEconomy().city(1).war[3];
  // own refinery of the home city 1 destroyed by himself: 0xE (-Level1[3]) and no expulsion
  pump([&] { return srv->refineryScores() == rsc5 + 1; }, 2000);
  const bool ownLoss = CK(srv->refineryScores() == rsc5 + 1) &&
                       CK(bobSession.player.score == 100000 + srv->scoreTable().scoreByAction(0xE, 0)) &&
                       CK(srv->scoreTable().scoreByAction(0xE, 0) == -20000) && CK(bobSession.player.city == 1);
  refineryScoreNet = refineryScoreNet && ownLoss;
  std::printf("  refinery points: set %d, forged %d, lost %d, own %d\n", setPts, forgedUnit,
              lostPts, ownLoss);
  std::printf("  supremacy: login %d, war %d, ceasefire %d\n", warLogin, atWar, ceaseFire);
  bool towers = false;
  refineryTowers(cargo, towers);
  bool stockNet = false;
  refineryStock(cargo, stockNet);
  bool mailNet = false;
  refineryMailbox(cargo, owned, states, mailNet);
  bool account = false;
  refineryAccount(cargo, owned, states, account);
  refineryNet = CK(warLogin) && CK(atWar) && CK(ceaseFire) && CK(towers) && CK(stockNet) && CK(mailNet) && CK(account) && CK(rlogin) && CK(k >= 0) && CK(box1 > 0) && CK(noLaunch) && CK(moving) && CK(far) && CK(noItem) &&
                CK(order) && CK(launched) && CK(claimed) && CK(restart) && CK(hitRefused) && CK(freed) &&
                CK(srv->refusedRefinery() == rr0 + 7 + 5 + 7 + 9 + 6 + 3);  // + towers (228) + stock (230) + factory (231) + mailbox (229) + account (227)
}
