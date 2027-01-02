// FrontEnd (game/flow.h), refineries: docking, the owner hub, repairs, transport, account, mailbox, stock and factory.
#include "game/flow.h"
#include "game/flow_internal.h"
#include "core/portable.h"
#include "game/private_chat.h"
#include "game/itemhelp.h"
#include "game/moneylog.h"
#include "core/city.h"
#include "core/fixmath.h"
#include "core/textfile.h"
#include "game/lifesupport.h"
#include "game/cargo.h"
#include <cstdio>
#include <ctime>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <cctype>
#include <sys/stat.h>
#include "core/vfs.h"

namespace sarac {
using namespace flow_detail;


void FrontEnd::enterRefinery(const RefineryInfo& r) {
  refinery = r;
  leaveRefineryRequested = false;
  refScreen_ = RefineryScreens::Screen::Hub;  // FUN_00478b80 opens OWNERBOR.DLG first
  enter(State::Refinery);
}

// GS_MODE_DOCKINGREFINERY (0x10002, asm 0x531c3e): own refinery (+0x54 == 1) -> FUN_00478b80 owner screen at once;
// else online FUN_004ad310 (0x79 byte 4 = 1, DAT_006427fc = 0) and FUN_004789a0 opens the customer screen FUN_0050c9c0
// only when DAT_005c6010 == 0 (offline) or DAT_006427fc != 0 - set by the server's 0x86 for the refinery the player is
// docked at (FUN_004a8640). Until then the game goes on at sea.
bool FrontEnd::refineryDockReady(const RefineryInfo& r) {
  if (!online || r.own) return true;
  if (customerWait_ != r.index) {
    if (visitingRef_ >= 0 && visitingRef_ != r.index) refineryVisits.push_back({visitingRef_, false});
    refineryVisits.push_back({r.index, true});
    visitingRef_ = customerWait_ = r.index;
    customerReady_ = customerPrices_ = false;
    customerProducedOf_ = -1;
    visitPrices_.first = -1;
    sellInfo_.refinery = -1;
  }
  return customerReady_ && customerPrices_;
}

void FrontEnd::refineryDockAbandoned() {
  if (customerWait_ < 0 || state_ == State::Refinery) return;
  if (visitingRef_ == customerWait_) {
    refineryVisits.push_back({visitingRef_, false});
    visitingRef_ = -1;
  }
  customerWait_ = -1;
  customerReady_ = customerPrices_ = false;
}

void FrontEnd::openRefineryRemote(const std::vector<int>& own) {  // FUN_004776d0 / FUN_00501220 0xD
  if (own.empty() || !refineryInfoFor) return;
  refRemoteList_ = own;
  refRemoteSel_ = 0;  // FUN_00501140 with EDX = 0: FUN_00566400(1, 0), the first line
  refinery = refineryInfoFor(own[0]);
  leaveRefineryRequested = false;
  refScreen_ = RefineryScreens::Screen::Hub;
  refRemote_ = true;
  enter(State::Refinery);
}

void FrontEnd::switchRemoteRefinery(int line) {  // event 0x26: DAT_006435a4 / DAT_00643580 = the selected refinery
  if (line < 0 || line >= int(refRemoteList_.size()) || line == refRemoteSel_) return;
  auto go = [this, line] {
    if (state_ != State::Refinery || !refRemote_ || line >= int(refRemoteList_.size())) return;
    refRemoteSel_ = line;
    refinery = refineryInfoFor(refRemoteList_[size_t(line)]);
    enter(State::Refinery);
  };
  // FUN_00501220 0x26 (A178): the account +0x84 of the current refinery is empty -> question "%s\n%s\n%s" texts
  // 552 / 553 / 555 (OK / Abbrechen, DAT_00643524 = 1); event 0x2E with DAT_006200b0 == 1 switches, Cancel keeps the
  // refinery (FUN_00501140 puts the list cursor back on it)
  if (player.refinery(refinery.index).account == 0) {
    showOkCancel(catalog_.text(552) + "\n" + catalog_.text(553) + "\n" + catalog_.text(555), [go](bool ok) {
      if (ok) go();
    });
    return;
  }
  go();
}

bool FrontEnd::ownerHubOpen() const {
  return state_ == State::Refinery && refScreen_ == RefineryScreens::Screen::Hub && (refRemote_ || refinery.own);
}

void FrontEnd::leaveOwnerHub() {
  auto go = [this] {
    if (state_ != State::Refinery) return;
    if (!refRemote_) leaveRefineryRequested = true;  // DLG\MANPL\EXIT at the dock: undock
    enter(State::World);  // FUN_004777b0 (O hub, DAT_0062009c 1): back to the sea without undocking
  };
  if (!ownerHubOpen()) { go(); return; }
  if (refAccWaitMs_) return;  // DAT_006435b0: waiting for the server's answer about the account -> ignored
  // FUN_004faa50 / FUN_00501220 event 0x1D (Exit DAT_005d5810) and 0x14 (Esc), A178: an empty account +0x84 asks
  // "%s\n%s\n%s" texts 552 / 553 / 554 (OK / Abbrechen, DAT_00643568 = 1); event 0x2E: OK (DAT_006200b0 == 1)
  // leaves, Cancel stays in the hub
  if (player.refinery(refinery.index).account == 0) {
    showOkCancel(catalog_.text(552) + "\n" + catalog_.text(553) + "\n" + catalog_.text(554), [go](bool ok) {
      if (ok) go();
    });
    return;
  }
  go();
}

void FrontEnd::fillRefineryHub() {
  // FUN_004fc480 (asm 0x4ff27b..0x4ff6a0): control units Level 1..5 = rows 521/531/.. (label, +1 damage, +3 repair
  // costs, +4 "Nicht vorhanden"; repair buttons 189..193 = DAT_005d5838 + level - 1), torpedo towers Nr. 1..4 = rows
  // 721/731/741/751 (repair buttons 194..197 = DAT_005d583c + k). First every row: damage, button and costs hidden,
  // "Nicht vorhanden" shown; then per present unit / tower: damage "%s: %d %%" (text 159, +0x38 * 100 / +0x34, at
  // most 99) shown, "Nicht vorhanden" hidden; when damaged the repair button and costs (text 285 "Reparaturkosten:
  // %ld", FUN_00514b80 / FUN_005161d0)
  char buf[160];
  auto pct = [](int pts, int max) { return max == 0 ? 0 : std::min(99, pts * 100 / max); };
  auto row = [&](int base, int button, bool present, int pts, int max, int price) {
    view_->hidden.insert(base + 1);
    view_->hidden.insert(button);
    view_->hidden.insert(base + 3);
    view_->hidden.erase(base + 4);
    if (!present) return;
    view_->hidden.erase(base + 1);
    view_->hidden.insert(base + 4);
    const int p = pct(pts, max);
    std::snprintf(buf, sizeof buf, "%s: %d %%", catalog_.text(159).c_str(), p);
    view_->textOverride[base + 1] = buf;
    if (p != 0) {
      view_->hidden.erase(button);
      view_->hidden.erase(base + 3);
      std::snprintf(buf, sizeof buf, catalog_.text(285).c_str(), long(price));
      view_->textOverride[base + 3] = buf;
    }
  };
  for (int l = 1; l <= 5; ++l) {
    int pts = 0;
    bool present = false;
    for (size_t k = 0; k < refinery.unitLevels.size(); ++k)
      if (refinery.unitLevels[k] == l) {
        present = true;
        pts = k < refinery.unitDamage.size() ? refinery.unitDamage[k] : 0;
      }
    RefineryPlace pl;
    pl.level = l;
    pl.damage = pts * 10000;
    row(511 + 10 * l, 188 + l, present, pts, kBoxHitPoints, boxRepairPrice(pl, unitRepairRate(l)));
  }
  for (int k = 0; k < 4; ++k) {
    const bool exists = k < int(refinery.towers.size());
    const bool present = exists && refinery.towers[size_t(k)] != 0;
    const int pts = k < int(refinery.towerDamage.size()) ? refinery.towerDamage[size_t(k)] : 0;
    RefineryPlace pl;
    pl.torpedo = true; pl.level = 1; pl.damage = pts * 10000;
    row(721 + 10 * k, 194 + k, present, pts, kTowerHitPoints, towerRepairPrice(pl, towerRepairRate()));
    if (!exists) for (int d : {0, 1, 2, 3, 4}) view_->hidden.insert(721 + 10 * k + d);
  }
  // price regulators Level 1..4: "%d %%" (0x5d6b3c) of DAT_00643534[i] into 456/466/476/486 (asm 0x4fef6b). The
  // array lies in the zeroed .bss and is never loaded from a refinery (only stored into its +0x88.. on leaving,
  // FUN_00516470, which acts on foreign customers only): starts at 0 and keeps its values between refineries
  for (int i = 0; i < 4; ++i) {
    std::snprintf(buf, sizeof buf, "%d %%", priceRegs_[i]);
    view_->textOverride[456 + 10 * i] = buf;
  }
  // transporter prices per city (buttons 198..201 = SEL_CITY 1..4, FUN_00552d00)
  for (int c = 1; c <= 4; ++c) {
    view_->textOverride[642 + 10 * c] = cityNameBySel(c) + " Preis:";
    view_->textOverride[643 + 10 * c] = std::to_string(transportPrice(c, homeCity));
  }
  // FUN_004fc480: 775/776 only while the effective level lags behind the built one; 776 = text 549 "Ausbau zu
  // Level %d" with FUN_00516ce0(0)
  if (refinery.level == refinery.builtLevel) {
    view_->hidden.insert(775);
    view_->hidden.insert(776);
  } else {
    char buf[96];
    std::snprintf(buf, sizeof buf, catalog_.text(549).c_str(), refinery.builtLevel);
    view_->textOverride[776] = buf;
    view_->hidden.erase(775);
    view_->hidden.erase(776);
  }
  // FUN_004fc480: 490 credits, 493 the refinery account "%ld" (+0x84); 492 the input of the new total
  view_->textOverride[493] = std::to_string(player.refinery(refinery.index).account);
  view_->textOverride[492] = view_->focusInput == 492 ? refAccText_ : "";
  // FUN_00519920: automatic transport check box 511 (+ label 512) only for citizens
  if (homeCity < 1 || homeCity > 4) { view_->hidden.insert(511); view_->hidden.insert(512); }
  // FUN_004fc480: sale to the home city (FUN_00517bb0) - 665 text 376 with the city, 666 text 286 with the price
  if (refinery.sellable && homeCity >= 1 && homeCity <= 4) {
    char buf[160];
    std::snprintf(buf, sizeof buf, catalog_.text(376).c_str(), cityNameBySel(homeCity).c_str());
    view_->linesOverride[665] = {buf};
    std::snprintf(buf, sizeof buf, catalog_.text(286).c_str(), long(refinery.cityPrice));
    view_->textOverride[666] = buf;
  } else {
    view_->hidden.insert(665);
    view_->hidden.insert(666);
  }
}

int FrontEnd::towerRepairRate() const {  // WEAPON_TORPEDO_TOWER loose number (18) = repair rate (FUN_005161d0 device 0x44)
  for (const CatalogItem& it : catalog_.items)
    if (it.keyword == "WEAPON_TORPEDO_TOWER") return it.numbers.empty() ? 0 : it.numbers[0];
  return 0;
}

int FrontEnd::unitRepairRate(int level) const {  // REFINERY_BOX_<level> loose number 0 (FUN_005114b0 param 2)
  const std::string kw = "REFINERY_BOX_" + std::to_string(level);
  for (const CatalogItem& it : catalog_.items)
    if (it.keyword == kw) return it.numbers.empty() ? 0 : it.numbers[0];
  return 0;
}

std::string FrontEnd::repairUnit(int level) {
  // FUN_004faa50 buttons 189..193: FUN_00517a50(level) unit, FUN_00514c60 (level set, damage points != 0, own
  // refinery), price FUN_00514b80 > credits -> OK box DLG\G_OK text 235; else credits -= price, FUN_00514ca0
  // (single player: +0x38 = 0), FUN_00501120 (redraw)
  if (!refinery.own) return "";
  size_t k = 0;
  while (k < refinery.unitLevels.size() && refinery.unitLevels[k] != level) ++k;
  if (k == refinery.unitLevels.size()) return "";
  if (refinery.unitDamage.size() <= k) refinery.unitDamage.resize(k + 1, 0);
  int& pts = refinery.unitDamage[k];
  if (pts == 0) return "";
  RefineryPlace pl;
  pl.level = level;
  pl.damage = pts * 10000;
  const int price = boxRepairPrice(pl, unitRepairRate(level));
  if (!player.debug && player.credits < price) {  // FUN_004faa50 / FUN_00501220: +0x530 free
    showOkBox(catalog_.text(235));
    return catalog_.text(235);
  }
  if (!player.debug) player.credits -= price;
  pts = 0;
  if (repairUnitInWorld) repairUnitInWorld(refinery.index, level);
  if (state() == State::Refinery && view_) {
    view_->textOverride[490] = std::to_string(player.credits);
    fillRefineryHub();
  }
  return "";
}

std::string FrontEnd::repairTower(int tower) {
  if (!refinery.own || tower < 0 || tower >= int(refinery.towers.size()) || !refinery.towers[size_t(tower)]) return "";
  if (refinery.towerDamage.size() <= size_t(tower)) refinery.towerDamage.resize(size_t(tower) + 1, 0);
  int& pts = refinery.towerDamage[size_t(tower)];
  if (pts == 0) return "";  // FUN_00516260: nothing to repair
  RefineryPlace pl;
  pl.torpedo = true; pl.level = 1; pl.damage = pts * 10000;
  const int price = towerRepairPrice(pl, towerRepairRate());
  if (!player.debug && player.credits < price) {  // OK box DLG\G_OK with text 235 (not with +0x530)
    showOkBox(catalog_.text(235));
    return catalog_.text(235);
  }
  if (!player.debug) player.credits -= price;
  pts = 0;
  if (repairTowerInWorld) repairTowerInWorld(refinery.index, tower);
  if (state() == State::Refinery && view_) {
    view_->textOverride[490] = std::to_string(player.credits);
    fillRefineryHub();
  }
  return "";
}

std::string FrontEnd::callTransport(int city) {
  if (city < 1 || city > 4 || !refinery.own) return "";
  RefineryEconomy& e = player.refinery(refinery.index).eco;
  auto fmt = [](const std::string& f, const std::string& a) {
    std::string r = f;
    if (const auto p = r.find("%s"); p != std::string::npos) r.replace(p, 2, a);
    return r;
  };
  if (e.goods.empty()) return fmt(catalog_.text(274), refinery.name);  // FUN_00517aa0: "Raffinerie %s ist leer"
  const int price = transportPrice(city, homeCity);
  if (!player.debug && player.credits < price) return catalog_.text(235);  // FUN_004faa50 / FUN_00501220: +0x530 free
  // Transport_CanCall FUN_00552c10: the effective level FUN_00516ce0(1) is 0, or online the player's city is at war
  // with the target city (Player_AtWarWith FUN_004c3760) -> nothing happens (no text, no ship)
  if (refinery.level == 0) return "";
  if (online && playerAtWar && playerAtWar(city)) return "";
  if (online) {  // FUN_00552c80 with VNet: 0x6D; the server books the price and the stock (A260)
    transportCalls.push_back({refinery.index, city});
    return fmt(catalog_.text(342), cityNameBySel(city)) + " " + fmt(catalog_.text(343), refinery.name);
  }
  if (!player.debug) player.credits -= price;
  // FUN_00552960 -> FUN_00517ac0: the transport ship takes a copy of the contents, the refinery is empty. In the
  // single-player path the ship is deleted with that copy after reaching the city gate (FUN_00552ac0 ->
  // FUN_00552a50 -> FUN_00552650(0)): no credit (the server credits it in the network game, message 559).
  transportGoods = e.goods;
  e.goods.clear();
  transportRequest = {refinery.index, city};  // the world starts the ship (main loop)
  return fmt(catalog_.text(342), cityNameBySel(city)) + " " + fmt(catalog_.text(343), refinery.name);
}

void FrontEnd::openRefineryScreen(RefineryScreens::Screen s) {
  refScreen_ = s;
  enter(State::Refinery);
}

long msvcAtol(const std::string& t) {
  size_t i = 0;
  while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
  const bool neg = i < t.size() && t[i] == '-';
  if (i < t.size() && (t[i] == '-' || t[i] == '+')) ++i;
  uint32_t v = 0;
  for (; i < t.size() && std::isdigit(static_cast<unsigned char>(t[i])); ++i) v = v * 10u + uint32_t(t[i] - '0');
  if (neg) v = 0u - v;
  return static_cast<long>(static_cast<int32_t>(v));
}

void FrontEnd::commitRefineryAccount() {
  // FUN_004faa50 event 0x25: only digits and blanks (else 592), the new total N (FUN_0057925b)
  bool digits = !refAccText_.empty();
  for (char c : refAccText_) digits = digits && (c == ' ' || std::isdigit(static_cast<unsigned char>(c)));
  if (!digits) {
    if (!refAccText_.empty()) showOkBox(catalog_.text(592));
    return;
  }
  // FUN_0057925b is the MSVC atol: blanks skipped, optional sign, digits accumulated in a 32-bit int without overflow
  // check - more than 9 digits wrap, and only then N < 0 (text 369, A253); std::atol would be 64 bit on this platform
  const long n = msvcAtol(refAccText_);
  refAccText_.clear();
  if (n < 0) { showOkBox(catalog_.text(369)); return; }
  const int r = refinery.index;
  const long acc = player.refinery(r).account;
  char buf[256];
  if (long(player.credits) + acc < n) {  // 370 "Du hast keine %ld Credits für das Raffinerie-Konto"
    std::snprintf(buf, sizeof buf, catalog_.text(370).c_str(), n);
    showOkBox(buf);
    return;
  }
  if (acc == n) return;
  // 371 "Überweise %ld Credits ..." / 372 "Buche %ld Credits ... ab?"; DAT_006435ac = account - N
  std::snprintf(buf, sizeof buf, catalog_.text(acc < n ? 371 : 372).c_str(), acc < n ? n - acc : acc - n);
  showOkCancel(buf, [this, r, n](bool ok) {  // event 0x2E (DAT_006200b0 == 1)
    if (!ok || state_ != State::Refinery || refinery.index != r || !refinery.own) return;
    Player::RefineryState& rs = player.refinery(r);
    if (!online) {  // single player: booked at once
      player.credits += int(rs.account - n);
      rs.account = n;
      save();
    } else if (long(player.credits) + rs.account < n) {  // 373 + 370: the account changed in the meantime
      char b[256];
      std::snprintf(b, sizeof b, catalog_.text(370).c_str(), n);
      showOkBox(catalog_.text(373) + "\n" + b);
      return;
    } else {  // FUN_004aced0 (byte 3 refinery, 32-bit N - account), wait for the answer
      refAccPending_ = rs.account - n;
      refAccWaitMs_ = now_ ? now_ : 1;
      refineryAccountOut.emplace_back(r, int(n - rs.account));
    }
    fillRefineryHub();
  });
}

void FrontEnd::refineryAccountAnswer(int r, bool done, int amount) {
  if (r < 0) return;
  if (done) {  // FUN_004a7280: +0x84 = total; the dialog (kind 1, own answer): credits += DAT_006435ac
    player.refinery(r).account = amount;
    if (refAccWaitMs_ && refinery.index == r) {
      player.credits += int(refAccPending_);
      refAccPending_ = 0;
      refAccWaitMs_ = 0;
    }
  } else if (refAccWaitMs_) {  // FUN_004a72f0 -> kind 3: text 359 "Kann diesen Vorgang nicht ausführen"
    refAccPending_ = 0;
    refAccWaitMs_ = 0;
    if (state_ == State::Refinery) showOkBox(catalog_.text(359));
  }
  refreshRefinery();
}

void FrontEnd::fillMailbox() {
  if (!view_ || state_ != State::Refinery || refScreen_ != RefineryScreens::Screen::Messages) return;
  // FUN_00503710 / FUN_00503310: "%02d.%02d.%04d" (day, month, year) and "%02d:%02d:%02d" from the server time
  std::vector<std::string> rows;
  view_->lineColor[501].clear();
  for (size_t i = 0; i < mailbox_.size(); ++i) {
    const MailLine& m = mailbox_[i];
    const std::time_t tt = std::time_t(m.time);
    const std::tm tm = utcTime(tt);
    char d[40], t[40];  // (room for any int: no truncation warning)
    std::snprintf(d, sizeof d, "%02d.%02d.%04d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
    std::snprintf(t, sizeof t, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    rows.push_back(m.name + "\t" + d + "\t" + t + "\t" + m.text);
    if (mailMarked_.count(i)) view_->lineColor[501][int(i)] = 0xFFE0;  // marked (+0x150)
  }
  view_->linesOverride[501] = rows;
  if (rows.empty()) view_->hidden.erase(411);  // "Keine Nachrichten"
  else view_->hidden.insert(411);
  view_->textOverride[704] = mailText_;
  view_->textOverride[778] = mailSubject_;
}

void FrontEnd::mailboxReceived(int r, const std::vector<MailLine>& lines) {
  if (r != mailboxOf_) {
    mailboxOf_ = r;
    mailMarked_.clear();
  }
  mailbox_ = lines;
  std::erase_if(mailMarked_, [&](size_t l) { return l >= mailbox_.size(); });
  fillMailbox();
}

void FrontEnd::refinerySold(int r) {
  if (r != refSalePending_) return;
  refSalePending_ = -1;
  // FUN_00517ce0: price (the account came with the state, World::applyRefinery); text 249, kind 1, unit 3, amount 1
  player.credits += refSalePrice_;
  addMoneyRecord(cityNameBySel(player.lastHome), catalog_.text(249), 1, 3, 1, refSalePrice_);
  player.refinery(r).state = 3;
  save();
}

void FrontEnd::stockReceived(int r, const std::array<int, 4>& regulators,
                             const std::vector<std::pair<int, int>>& goods) {
  // 0x4D / 0x48: the server's stock replaces the own copy; the regulators of the shown refinery go to the hub
  // (DAT_00643534, A256)
  player.refinery(r).eco.goods = goods;
  if (state_ != State::Refinery || !view_ || refinery.index != r || !refinery.own) return;
  for (int i = 0; i < 4; ++i) priceRegs_[i] = regulators[size_t(i)];
  if (refScreen_ == RefineryScreens::Screen::Hub) refreshRefinery();
  else refUi_.redraw(*view_);
}

void FrontEnd::sellInfoReceived(int r, bool cityOwned, long account, int total, const std::array<int, 4>& regulators) {
  sellInfo_ = {r, cityOwned, account, total, regulators};  // 0x5E: refinery +0x84 / +0x88.. of the visited refinery
  applySellInfo();
}

void FrontEnd::factoryReceived(int r, bool autoProduction, const std::array<int, 4>& points,
                               const std::vector<RefineryOrder>& queue, const std::vector<RefineryOrder>& produced) {
  RefineryEconomy& e = player.refinery(r).eco;  // 0x84 / 0x82 echo: the server's factory replaces the own copy
  for (int i = 0; i < 4; ++i) e.points[i] = points[size_t(i)];
  e.queue = queue;
  e.produced = produced;
  if (state_ != State::Refinery || !view_ || refinery.index != r || !refinery.own) return;
  refUi_.autoProduction = autoProduction;
  if (refScreen_ != RefineryScreens::Screen::Hub) refUi_.redraw(*view_);
}

void FrontEnd::foreignProducedReceived(int r, const std::vector<RefineryOrder>& produced) {
  customerProducedOf_ = r;
  customerProduced_ = produced;
  // FUN_004a8640: docked (+0x3E8) at this refinery (+0x3EC) -> DAT_006427fc = 1 (here with its 0x83, see refineryDockReady)
  if (r == customerWait_) customerReady_ = true;
  if (state_ != State::Refinery || !view_ || refinery.own || refinery.index != r) return;
  foreignEco_.produced = produced;  // 0x86 -> FUN_0050c9c0 list (+0x144)
  refUi_.redraw(*view_);
}

// FUN_004f6c90 on the price edits: the own refinery's price i (+0x128 + 4i) -> 0x83 FUN_004ad600 with all six
void FrontEnd::commitUpgradePrice() {
  const int i = view_ ? view_->focusInput - 681 : -1;
  if (view_) view_->focusInput = -1;
  refUi_.priceEdit = -1;
  if (i < 0 || i > 5 || refUi_.priceText.empty()) return;
  const long v = std::min<long>(std::atol(refUi_.priceText.c_str()), 0xFFFFFF);
  refUi_.priceText.clear();
  auto& prices = player.refinery(refinery.index).upgradePrices;
  prices[size_t(i)] = int(v);
  if (online) upgradePricesOut.push_back({refinery.index, prices});
}

void FrontEnd::upgradePricesReceived(int r, const std::array<int, 6>& prices, bool own) {
  if (own) {  // the server's prices of the own refinery (login / echo)
    player.refinery(r).upgradePrices = prices;
    player.refinery(r).upgradePricesKnown = true;
  } else {
    visitPrices_ = {r, prices};  // FUN_004a82e0: refinery +0x148 of the visited refinery
    if (r == customerWait_) customerPrices_ = true;
  }
  if (state_ != State::Refinery || !view_ || refinery.index != r) return;
  if (!own && !refinery.own) {
    refUi_.upgradePrices = prices;
    refUi_.upgradePricesKnown = true;
  }
  if (refScreen_ != RefineryScreens::Screen::Hub || !refinery.own) refUi_.redraw(*view_);
}

void FrontEnd::applySellInfo() {
  if (state_ != State::Refinery || !view_ || refinery.own || sellInfo_.refinery != refinery.index) return;
  refUi_.cityOwned = sellInfo_.cityOwned;
  refUi_.customerAccount = sellInfo_.account;
  refUi_.stockTotal = sellInfo_.total;
  for (int i = 0; i < 4; ++i) refUi_.regulators[i] = sellInfo_.regs[size_t(i)];
  refUi_.redraw(*view_);
}

void FrontEnd::refreshRefinery() {
  if (state_ == State::Refinery && view_ && refScreen_ == RefineryScreens::Screen::Hub && refinery.own) {
    view_->textOverride[490] = std::to_string(player.credits);
    fillRefineryHub();
  }
}

void FrontEnd::sellRefinery(int index, int price) {
  player.credits += price + int(player.refinery(index).account);  // FUN_00517ce0: + account +0x84
  player.refinery(index).account = 0;
  // FUN_00517ce0 (0x517d44): city of FUN_004bff40 (at sea +0x3CE), text 249, kind 1, unit 3, amount 1
  addMoneyRecord(cityNameBySel(player.lastHome), catalog_.text(249), 1, 3, 1, price);
  Player::RefineryState& rs = player.refinery(index);
  rs.state = 3;
  if (sellRefineryInWorld) sellRefineryInWorld(index);
}

}  // namespace sarac
