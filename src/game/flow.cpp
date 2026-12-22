#include "game/flow.h"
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
namespace {
constexpr int kKeyEscape = 27, kKeyReturn = 13, kKeyBackspace = 8;  // SDL keycodes for these keys
constexpr int kKeyDelete = 0x7F, kKeyF2 = 0x4000003B, kKeyF3 = 0x4000003C, kKeyUp = 0x40000052,
              kKeyDown = 0x40000051;  // SDL keycodes
constexpr size_t kMinPassword = 8, kMaxPasswordBytes = 200;  // as net::auth::validPassword (A303)

// UTF-8 -> cp1252 for the Latin-1 range (fonts are cp1252-indexed).
std::string utf8ToCp1252(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      out += char(c);
    } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
      const unsigned cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      if (cp < 0x100) out += char(cp);
      ++i;
    } else {
      while (i + 1 < s.size() && (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80) ++i;
    }
  }
  return out;
}
// Werft: FUN_0047a370 (mode DAT_005c9b6c = 0; SARAC_P.DLG in pirate cities)
const char* const kShipyardDialog = "DLG\\BUYSELL\\SARAC.DLG";
const char* const kMoneyDialog = "DLG\\BUYSELL\\BSMONEY.DLG";
const char* const kGMoneyDialog = "DLG\\CARGO\\GMONEY.DLG";  // sea: cargo 244 -> FUN_004785f0 (DAT_0062009c 2) -> FUN_004efc50  // FUN_00477370 (DAT_0062009c == 2) -> FUN_004f04b0
// Agententreff: FUN_004795e0 (CHAT_CIT.DLG; CHAT_PIR.DLG in pirate cities, see departmentFile)
const char* const kAgentsDialog = "DLG\\CHAT\\CHAT_CIT.DLG";
}  // namespace

FrontEnd::FrontEnd(const Vfs& vfs)
    : vfs_(vfs), ui_(vfs), catalog_(loadCatalog(vfs)), classes_(loadShipClasses(vfs)), ranks_(loadRanks(vfs)),
      prizes_(loadPrizes(vfs)) {
  shop_.onPoints = [this](int event, int index) { awardPoints(player.points, prizes_, event, index); };
  shop_.onCityTrade = [this](const Shop::CityTradeOut& t) {
    if (online) cityTrades.push_back({shop_.cityId, t, currentOutpost >= 0 ? currentOutpost + 1 : 0});
  };
  refUi_.licences = &licences_;
  shop_.rankOf = [this](long pts) { return sarac::rankOf(prizes_, pts); };
  auto money = [this](const std::string& a, const std::string& b, int kind, int unit, int qty, int sum) {
    addMoneyRecord(a, b, kind, unit, qty, sum);
  };
  shop_.onMoney = money;
  dock_.onMoney = money;
  yard_.onMoney = money;
  keymap.load(vfs, int(vfs.edition()));  // DAT_00639754
  newPlayer();  // **approximation** A225: placeholder until a game starts (State_Intro equips this player already)
  enter(State::Intro);
}

void FrontEnd::loadShip() {
  if (player.shipClass < 0 || player.shipClass >= int(classes_.size())) player.shipClass = 0;
  const ShipClass c = classes_.empty() ? ShipClass{} : classes_[size_t(player.shipClass)];
  // FUN_004a47e0 / FUN_004cbad0: cargo space of the class, then FUN_00416580(HitPointsFactor * 0.01)
  player.ship.load(vfs_, c.cargoType, c.hitPointsFactor);
  player.ship.armorIcons = c.armorIcons;
  player.ship.ductIcons = c.ductIcons;
  player.cargo.resize(size_t(c.bays()), -1);
}

// DAT_005c9b24 (18 dwords up to 0x5c9b6c): the city's mask regions 1-6 (leave), 11-13, 21-23, 31-33, 41-43
bool FrontEnd::cityRegionListed(int id) {
  static const int kRegions[] = {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 31, 32, 33, 41, 42, 43};
  return std::find(std::begin(kRegions), std::end(kRegions), id) != std::end(kRegions);
}

// Player +0x3C1 (home) == +0x3CC (current city)
bool FrontEnd::inHomeCity() const { return citySelId() != 0 && citySelId() == homeCity; }
// FUN_004c8a30 (asm 0x4c8d2a): the shipyard opens in the home city or when home and city are both pirate cities (> 4)
bool FrontEnd::shipyardHere() const { return inHomeCity() || (homeCity > 4 && citySelId() > 4); }

// FUN_004a49a0 (0x25) / FUN_004a8e70 (0xA5): +0x3C8 += amount and a money record (texts by DAT_0060e7f0 + 4 * id:
// 96 "Geld", 249 "Raffinerie", 307 "Raffinerie-Transport", 332 "Gütertransport"). 0x25: 2 credits only, 3 refinery
// (249, 96, kind 6), 4 transport (307, 332, kind 7), 5 salary (home city, 96, kind 5); the salary message box 669/670
// (FUN_0043a880, 3000 ms, only at sea) shows the platform (main.cpp). 0xA5: 1 transfer (name, 96, kind 4, with the time of the row), 4
// transport (307, 332, kind 7). Kind 1 of 0x25 (a transfer between two players) comes with the trade.
void FrontEnd::moneyReceived(int source, int kind, int amount, int64_t time, const std::string& name) {
  std::string a, b;
  int k = -1;
  if (source == 0x25) {
    if (kind < 2 || kind > 5) return;
    if (kind == 3) { a = catalog_.text(249); b = catalog_.text(96); k = 6; }
    if (kind == 4) { a = catalog_.text(307); b = catalog_.text(332); k = 7; }
    if (kind == 5) { a = cityNameBySel(homeCity); b = catalog_.text(96); k = 5; }
    time = std::time(nullptr);
  } else if (source == 0xA5) {
    if (kind == 1) { a = name; b = catalog_.text(96); k = 4; }
    else if (kind == 4) { a = catalog_.text(307); b = catalog_.text(332); k = 7; }
    else return;
  } else {
    return;
  }
  player.credits += amount;
  if (k >= 0 && !saveDir.empty()) addMoney(saveDir / "money.dat", a, b, k, 3, 0, amount, time);
}

// FUN_004c3430 into <save folder>/money.dat (the original keeps it in its working directory) with the local time
void FrontEnd::addMoneyRecord(const std::string& a, const std::string& b, int kind, int unit, int qty, int sum) {
  if (saveDir.empty()) return;
  addMoney(saveDir / "money.dat", a, b, kind, unit, qty, sum, std::time(nullptr));
}

// FUN_004ef3c0 + FUN_004ef930: list 402 = the records of money.dat (7 columns; a / kind / b wrapped to their column
// widths by FUN_00503510, continuation rows hold only those three), scrolled to the end (FUN_00566400); 453 = credits
void FrontEnd::fillMoneyPage() {
  if (!view_) return;
  view_->textOverride[453] = std::to_string(player.credits);
  view_->textOverride[404] = moneyName_;
  view_->textOverride[354] = moneyAmount_;
  const Widget* list = nullptr;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == 402 && w.tag == 'i') list = &w;
  if (!list) return;
  const Font* f = ui_.fontId(list->fontHeight ? list->fontHeight : 13);
  const int n = list->fields.size() > 16 ? list->fields[16] : 0;
  auto tab = [&](int k) { return k < n && size_t(17 + k) < list->fields.size() ? list->fields[size_t(17 + k)] : 0; };
  auto colWidth = [&](int col) {  // FUN_005670a0 (1-based): next tab - tab, the last one up to the list width
    return col < n ? tab(col) - tab(col - 1) : 305 - tab(col - 1);
  };
  auto width = [&](const std::string& t) { return f ? f->textWidth(t) : int(t.size()) * 6; };
  // FUN_00503510: words while they fit; the first word of a row cut to the characters that fit (FUN_00503480)
  auto wrap = [&](std::string& rest, int w) {
    size_t p = rest.find_first_not_of(' ');
    if (p == std::string::npos) { rest.clear(); return std::string(); }
    rest = rest.substr(p);
    std::string line;
    bool first = true;
    while (!rest.empty()) {
      const size_t e = rest.find(' ');
      const std::string word = rest.substr(0, e);
      if (first) {
        std::string fit;
        for (char c : word) { if (width(fit + c) > w) break; fit += c; }
        if (fit.empty() && !word.empty()) fit = word.substr(0, 1);
        if (fit.size() < word.size()) { rest = rest.substr(fit.size()); return fit; }
        line = word;
        first = false;
      } else {
        if (width(line + " " + word) > w) return line;
        line += " " + word;
      }
      rest = e == std::string::npos ? std::string() : rest.substr(e);
      const size_t q = rest.find_first_not_of(' ');
      rest = q == std::string::npos ? std::string() : rest.substr(q);
    }
    return line;
  };
  std::vector<std::string> rows;
  if (!saveDir.empty())
    for (const MoneyRecord& r : readMoney(saveDir / "money.dat")) {
      const MoneyCells c = moneyCells(r, catalog_);
      std::string a = c.a, k = c.kind, b = c.b;
      bool firstRow = true;
      do {
        const std::string ca = wrap(a, colWidth(3)), ck = wrap(k, colWidth(4)), cb = wrap(b, colWidth(5));
        rows.push_back((firstRow ? c.date + "\t" + c.time : std::string("\t")) + "\t" + ca + "\t" + ck + "\t" + cb +
                       "\t" + (firstRow ? c.qty + "\t" + c.sum : std::string("\t")));
        firstRow = false;
      } while (!a.empty() || !k.empty() || !b.empty());
    }
  const int vis = list->fields.empty() ? 27 : std::max(1, list->fields[0]);
  view_->linesOverride[402] = rows;
  view_->lineScroll[402] = std::max(0, int(rows.size()) - vis);
}

// FUN_004a49a0 kind 1 (own station: account -= amount, money record kind 3 with the receiver's name; else += amount,
// kind 4 with the sender's) / FUN_004efb10 (0x24): OK box text 607 "Es gibt keinen Spieler mit dem Namen" + name
void FrontEnd::transferResult(int result, int amount, const std::string& name) {
  if (result == 2) {
    okBox_ = catalog_.text(607) + " " + name;
    return;
  }
  player.credits += result == 0 ? -amount : amount;
  addMoneyRecord(name, catalog_.text(96), result == 0 ? 3 : 4, 3, 0, amount);
  if (view_ && moneyPage()) fillMoneyPage();
}

// FUN_004f04b0 event 0x1D: 245 back to the warehouse, 404 / 354 input fields, 239 "Überweise Geld" (offline: the
// amount leaves the account - the transfer itself needs the server): amount > credits -> 235; name (trimmed) = own
// name -> 308; amount with a non-digit -> 592; amount <= 0 -> 592
bool FrontEnd::moneyPage() const { return departmentDlg_ == kMoneyDialog || departmentDlg_ == kGMoneyDialog; }

bool FrontEnd::moneyClick(int id) {
  if (id == 245 && seaCargo_) {  // FUN_004efc50: 245 -> DAT_0062009c 2, FUN_00478740 -> cargo screen (FUN_004785b0)
    openCargoAtSea();
    return true;
  }
  if (id == 245) {
    departmentDlg_ = shopDialog();
    enter(State::Department);
    return true;
  }
  if (id == 404 || id == 354) {
    view_->focusInput = id;
    return true;
  }
  if (id != 239) return false;
  const int amount = std::atoi(moneyAmount_.c_str());
  if (player.credits < amount) { okBox_ = catalog_.text(235); return true; }
  std::string name = moneyName_;
  while (!name.empty() && name.front() == ' ') name.erase(name.begin());
  while (!name.empty() && name.back() == ' ') name.pop_back();
  if (!name.empty() && name == playerName) { okBox_ = catalog_.text(308); return true; }
  for (char c : moneyAmount_)
    if (c != ' ' && !std::isdigit(static_cast<unsigned char>(c))) { okBox_ = catalog_.text(592); return true; }
  if (amount <= 0) { okBox_ = catalog_.text(592); return true; }
  if (online) transferOut.push_back({amount, name});  // FUN_004ac6e0: the account changes with the answer
  else player.credits -= amount;
  moneyName_.clear();
  moneyAmount_.clear();
  fillMoneyPage();
  return true;
}

// FUN_004f67f0: levels 0 / 1 (Smart, Manuelle Zündung) 300000, the others 700000, +50000 outside the home city
// (Player +0x3C1 != DAT_006434ac)
int FrontEnd::licencePrice(int level) const { return sarac::licencePrice(level, homeCity == citySelId()); }

// drydock 998 (FUN_004f4e30 0x4f54a4): the drydock widgets are hidden (227, 228, 239, 240, 606, 224..226, 510..512,
// 831, 832, 765, 303, 304), 998 turns grey (0x80, 0x80, 0x80), then FUN_0047ae70 opens LICENCE.DLG over it as a
// sub window (FUN_00435070 with the current state as follow-up; the drydock stays on the dialog stack)
namespace {
constexpr uint16_t rgb565(int r, int g, int b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
constexpr int kLicenceHidden[] = {227, 228, 239, 240, 606, 224, 225, 226, 510, 512, 511, 831, 832, 765, 303, 304};
}
void FrontEnd::openLicence() {
  auto d = loadDialog(vfs_, "DLG\\BUYSELL\\LICENCE.DLG");
  if (!d || !view_) return;
  for (int id : kLicenceHidden) view_->hidden.insert(id);
  view_->textColor[998] = rgb565(0x80, 0x80, 0x80);
  licence_ = std::make_unique<DialogView>();
  licence_->dlg = std::move(*d);
  // handler 0x4f64f0 0xD: the background 999 is disabled (vtable +0x18(0), 0x4f655d), as are the ticks 140+i
  // (FUN_004f6830), so they do not swallow the clicks
  for (int id : {999, 140, 141, 142, 143, 144, 145}) licence_->disabled.insert(id);
  refreshLicence();
}

// FUN_004f6830: 453 = credits; per level i: bought -> tick 140+i, no price 110+i / button 120+i; else the price and
// the button only where the level is offered (city mask, FUN_00553220 with DAT_006434ac)
void FrontEnd::refreshLicence() {
  DialogView& v = *licence_;
  v.textOverride[453] = std::to_string(player.credits);
  const int sel = citySelId();
  for (int i = 0; i < 6; ++i) {
    const bool own = (licences_ >> i) & 1;
    const bool offered = sel >= 1 && ((kUpgradeLevels[i].cityMask >> (sel - 1)) & 1);
    auto show = [&](int id, bool on) { if (on) v.hidden.erase(id); else v.hidden.insert(id); };
    show(140 + i, own);
    show(110 + i, !own && offered);
    show(120 + i, !own && offered);
    if (!own && offered) v.textOverride[110 + i] = std::to_string(licencePrice(i));
  }
}

// handler 0x4f64f0 event 0x1D: 998 ends the dialog; 120..125 buy level i where offered: price > credits -> OK box
// 235, else pay, money record (city, "%s %s" level name + text 360, kind 0, unit 1, sum = price), licence set
void FrontEnd::licenceClick(int id) {
  if (id == 998) {  // handler returns 0: the sub window closes (FUN_00434cf0 pops the dialog stack)
    licence_.reset();
    // the drydock keeps its selection; its next refresh (event 0x2E -> FUN_004f4c80 -> FUN_004f3830) shows the
    // elements again and colours 998 green (0, 0xFF, 0); 765 stays runtime-only, 606 follows the selection
    if (view_) {
      for (int id : kLicenceHidden)
        if (id != 765 && id != 606) view_->hidden.erase(id);
      view_->textColor[998] = rgb565(0, 0xFF, 0);
      if (dockActive_) dock_.redraw(*view_);
    }
    return;
  }
  if (id < 120 || id > 125) return;
  const int i = id - 120;
  const int sel = citySelId();
  if (sel < 1 || !((kUpgradeLevels[i].cityMask >> (sel - 1)) & 1)) return;
  const int price = licencePrice(i);
  if (price > player.credits) { okBox_ = catalog_.text(235); return; }
  player.credits -= price;
  addMoneyRecord(cityNameBySel(sel), catalog_.text(kUpgradeLevels[i].nameText) + " " + catalog_.text(360), 0, 1, 0,
                 price);
  licences_ |= 1 << i;
  if (online) licenceOut.push_back({licences_, sel});  // 0x88 (the original server) with the city
  refreshLicence();
}

std::string FrontEnd::cityNameBySel(int sel) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};
  return sel >= 1 && sel <= 6 ? cityName(kWorld[sel]) : std::string();
}

// city +0x120 (Name of the .CIT, '_' -> ' ') of the world city index c
std::string FrontEnd::cityName(int c) const {
  if (cityNames_.empty())
    for (const City& ci : loadAllCities(vfs_)) cityNames_.push_back(ci.name);
  return c >= 0 && size_t(c) < cityNames_.size() ? cityNames_[size_t(c)] : std::string();
}

// Start equipment: one main oxygen balloon and one main power storage installed and full. The original creation of
// a new agent's devices was not found (server side?) - **assumption** (A72); without them the agent suffocates.
void FrontEnd::installStartTanks() {
  for (const auto& it : catalog_.items)
    if (it.keyword == "MAIN_OXYGEN_BALLOON" || it.keyword == "MAIN_POWER_STORAGE") {
      const ShipSystems::Tank t = ShipSystems::tankFromItem(it);
      if (const int s = player.ship.freeTankSlot(t.kind); s >= 0) player.ship.installTank(s, t);
    }
}

void FrontEnd::startEquipment() {
  const bool combat = mode == GameMode::TeamCombat || mode == GameMode::FreeForAll;
  cargo::startEquipment(player, catalog_, vfs_, combat, !combat && mode != GameMode::Demo, rankFor(ranks_, player.points) == 0,
                        !combat && mode == GameMode::Demo);
}

void FrontEnd::newPlayer() {
  player = Player();
  loadShip();
  installStartTanks();
}

void FrontEnd::newAgent() {
  player = Player();
  loadShip();
  startEquipment();
}

std::string FrontEnd::shopDialog() const {
  return classes_.empty() ? "dlg\\buysell\\shop24.dlg" : classes_[size_t(player.shipClass)].shopDialog;
}
std::string FrontEnd::repairDialog() const {
  return classes_.empty() ? "dlg\\buysell\\rep24.dlg" : classes_[size_t(player.shipClass)].repairDialog;
}

// pirate cities (+0x3CC > 4) open the pirate variants: FUN_0047a370 SARAC_P.DLG, FUN_00477370 BSMONEYP.DLG,
// FUN_004795e0 CHAT_PIR.DLG, asm 0x47730a / 0x47755e the class dialogs +0x3E0 ShopPirateDialog / +0x460
// RepairPirateDialog. They differ only in the background (bspodlp, CHAT\CITY\PIRATE\podlo); same handlers.
std::string FrontEnd::departmentFile() const {
  if (citySelId() <= 4) return departmentDlg_;
  const ShipClass c = classes_.empty() ? ShipClass{} : classes_[size_t(player.shipClass)];
  if (departmentDlg_ == kShipyardDialog) return "DLG\\BUYSELL\\SARAC_P.DLG";
  if (departmentDlg_ == kMoneyDialog) return "DLG\\BUYSELL\\BSMONEYP.DLG";
  if (departmentDlg_ == kAgentsDialog) return "DLG\\CHAT\\CHAT_PIR.DLG";
  if (departmentDlg_ == shopDialog()) return c.shopPirateDialog;
  if (departmentDlg_ == repairDialog()) return c.repairPirateDialog;
  return departmentDlg_;
}

bool FrontEnd::openDialog(const char* name) {
  std::string err;
  auto d = loadDialog(vfs_, name, &err);
  if (!d) {
    error_ = err;
    view_.reset();
    return false;
  }
  view_ = std::make_unique<DialogView>();
  view_->dlg = std::move(*d);
  view_->backgroundFallback = "DLG\\podlo";  // shown only when the city picture (DLG\city) is not rendered
  view_->vars["[st_playername]"] = playerName;
  view_->vars["[st_cityn]"] = (homeCity >= 1 && homeCity <= 4) ? cityNameBySel(homeCity) : "";
  return true;
}

void FrontEnd::showPage(int firstId, int count) {
  pageFirst_ = firstId;
  pageCount_ = count;
  for (int i = 0; i < count; ++i) {
    if (i == page_) view_->hidden.erase(firstId + i);
    else view_->hidden.insert(firstId + i);
  }
  view_->textOverride[2] = std::to_string(page_ + 1);          // page number label
  view_->textOverride[52] = "/" + std::to_string(count);
  if (page_ == 0) view_->hidden.insert(3); else view_->hidden.erase(3);           // <<
  if (page_ == count - 1) view_->hidden.insert(4); else view_->hidden.erase(4);   // >>
}

void FrontEnd::enter(State s) {
  licence_.reset();
  // salary at sea (home city 1..4): FUN_005321a0 (leaving a city) -> FUN_004c46c0: +0x3E0 = now - +0x3DC; entering a
  // department FUN_00532570 -> FUN_004c46f0: FUN_004c4590 settles, +0x3E0 = 0
  if (s == State::World && state_ != State::World && salaryBase_ == 0 && homeCity >= 1 && homeCity <= 4)
    salaryBase_ = std::time(nullptr) - player.salaryRest;
  if (s != State::Department) seaCargo_ = false;
  if (s != State::Refinery) refRemote_ = false;
  if (s != State::Refinery && visitingRef_ >= 0) {  // FUN_00478a30 on leaving: 0x79 byte 4 = 0
    refineryVisits.push_back({visitingRef_, false});
    visitingRef_ = -1;
    customerWait_ = -1;
  }
  if ((s == State::City || s == State::Department || s == State::Refinery) && salaryBase_ != 0 && !seaCargo_) {
    paySalary();
    salaryBase_ = 0;
  }
  state_ = s;
  stateStart_ = now_;
  page_ = 0;
  error_.clear();
  switch (s) {
    case State::Intro:
      view_.reset();
      introStep_ = introDone_ = 0;
      break;
    case State::CodeName:  // State_CodeName (0x476a30)
      licences_ = 0;         // FUN_00476250 -> FUN_00516560(0)
      closePassword();
      sp_ = {};
      openDialog("DLG\\LOGIN\\CODENAME.DLG");
      if (view_) {
        view_->focusInput = 1;
        view_->textOverride[1] = playerName;
        // arena combo box 20 (FUN_004c5cd0 event 0xD: FUN_00567650(DAT_005ddce0)); **assumption** A213: shown only
        // with a server address (offline there is no game instance to choose)
        if (netAddress.empty()) view_->hidden.insert(20);
      }
      break;
    case State::CombatSarac:  // Combat_ChooseSarac FUN_0047a4d0: CSARAC.DLG, handler FUN_004cbad0 (DAT_005c9b6c = 2)
      if (openDialog("DLG\\BUYSELL\\CSARAC.DLG")) {
        yard_.attachStart(*view_);
        yardActive_ = true;
      }
      break;
    case State::NetEnter:  // FUN_00474090: NET_ENT.DLG, labels 1..4 hidden ("Verbinde..." 10 and "Warte..." 7 stay)
      netFailed_ = false;
      closePassword();
      loginNote_.clear();
      if (openDialog("DLG\\LOGIN\\NET_ENT.DLG"))
        for (int id = 1; id <= 4; ++id) view_->hidden.insert(id);
      netRequest_ = true;
      break;
    case State::NetLost:  // FUN_00474600: NET_EX.DLG (only the "Exit" list), the lines are drawn by draw()
      closePassword();
      openDialog("DLG\\LOGIN\\NET_EX.DLG");
      break;
    case State::MainMenu:  // State_MainMenu (0x476b10): labels 11..14 depend on the mode
      if (openDialog("DLG\\LOGIN\\ENTER.DLG")) {
        view_->textOverride[10] = "Agentenname: " + playerName;
        const int show = mode == GameMode::Full ? 11 : mode == GameMode::TeamCombat ? 12
                       : mode == GameMode::FreeForAll ? 13 : 14;
        for (int id = 11; id <= 14; ++id) if (id != show) view_->hidden.insert(id);
        if (mode != GameMode::FreeForAll) view_->hidden.insert(20);  // deathmatch description
      }
      break;
    case State::Credits:
      openDialog("DLG\\LOGIN\\CREDITS.DLG");
      break;
    case State::RadioScreen: {
      // Dept_OpenAgents FUN_004795e0: at sea (+0x3CC == 0) CHAT_SUB.DLG; A54 online in a city the agents'
      // room CHAT_CIT.DLG (1..4) / CHAT_PIR.DLG (> 4) - all three with Chat_Handler FUN_004e8ad0, DAT_005dbd44 != 0
      const std::string dlg = !radioLink_.inCity ? std::string("DLG\\CHAT\\CHAT_SUB.DLG")
                              : citySelId() > 4  ? std::string("DLG\\CHAT\\CHAT_PIR.DLG")
                                                 : std::string(kAgentsDialog);
      if (openDialog(dlg.c_str())) {
        if (radioLink_.inCity) {
          view_->backgroundFallback = "DLG\\BUYSELL\\BSPODL";
          // FUN_004e8ad0 0xD with DAT_005dbd44: 47 "Privater Chat" off and locked (+0x14 / +0x18 0); no mini sonar 399 /
          // lamp 398 (FUN_004447f0 only at sea); 100 = name of the current city (+0x3CC -> city +0x120), centred by
          // spaces (FUN_00560c20)
          view_->hidden.insert(47);
          view_->disabled.insert(47);
          view_->textOverride[100] = centredBySpaces(*view_, 100, cityNameBySel(citySelId()));
        }
        radioInput_.clear();
        radioMemEdit_ = -1;
        radioMenuFreq_ = -1;
        radioMenuPerson_ = -1;
        radioSearch_.clear();
        radioSearchState_ = 0;
        view_->focusInput = 50;
        view_->textOverride[50] = "";
        // FUN_004e8ad0 0xD: lists 31/32 and heads 34/35 off; no private chat (45/55) and no booking (44/54) here
        // 45 "Beende privaten Chat" only with a private chat (FUN_004e7180: DAT_00603724), the grey 55 instead;
        // **assumption** A229: "Buche Kanal" 44 comes with the channel list (later part), the grey 54 meanwhile
        for (int id : {31, 32, 34, 35, 44, 45}) view_->hidden.insert(id);
        if (radioLink_.combat) {  // DAT_0063971c & 0x80: memories 2..4 fixed, no "Kanäle" page, search grey
          for (int id : {12, 13, 14, 38}) view_->disabled.insert(id);
          view_->textColor[60] = uint16_t(((150 & 0xf8) << 8) | ((150 & 0xfc) << 3) | (150 >> 3));
        }
        radioPageSet(30);
      }
      break;
    }
    case State::Scores:  // Game_ExitWorld FUN_00472530 (combat): SCORES.DLG, handler FUN_004c9d50, next FUN_00479f90
      if (openDialog("DLG\\LOGIN\\SCORES.DLG")) refreshScores();
      break;
    case State::Titles:
      if (openDialog("DLG\\LOGIN\\TITLES.DLG")) showPage(10, 2);
      break;
    case State::SelectCity:
      if (openDialog("DLG\\LOGIN\\SEL_CITY.DLG")) {
        view_->hidden.insert(mode == GameMode::Full ? 51 : 50);
        if (homeCity < 1) homeCity = 1;
        view_->selected = homeCity;
      }
      break;
    case State::Briefing:
      if (openDialog("DLG\\LOGIN\\BREEFING.DLG")) {
        showPage(10, 4);
        if (renderCity) {  // background DLG\city = rendered home city (like FUN_00472850)
          const int c = homeCity == 1 ? 3 : homeCity == 2 ? 0 : homeCity == 3 ? 1 : homeCity == 4 ? 2 : 0;
          renderCityBg(c);
          view_->externalBackground = &cityBg_;
        }
        view_->textOverride[1] = view_->vars["[st_cityn]"];
      }
      break;
    case State::City:  // State after SEL_DEP (FUN_00477040): rendered city + region ids
      save();
      quitAsked_ = false;  // FUN_004c8a30 event 0x0D
      if (openDialog("DLG\\CITY\\SEL_DEP.DLG")) {
        if (renderCity) renderCityBg(currentCity);
        if (!cityBg_.empty()) {
          view_->externalBackground = &cityBg_;
          view_->externalMask = &cityIds_;
        }
        if (!cityLocked_) view_->hidden.insert(60);  // "Du mußt die Stadt sofort verlassen!" (DAT_00642f20 == 3)
        // FUN_004c8a30 event 0x11: static text 70 = name of the docked city (DAT_006396fc[+0x3CC] + 0x120)
        view_->textOverride[70] = cityName(currentCity);
      }
      break;
    case State::AskPay:   // FUN_00476f50 -> handler FUN_004c8570 (React0.cpp)
    case State::AskJoin:  // FUN_00476fd0 -> handler FUN_004c83e0
      if (openDialog(state_ == State::AskPay ? "DLG\\CITY\\ASK2PAY.DLG" : "DLG\\CITY\\ASK2JOIN.DLG")) {
        if (renderCity) {  // DLG\city background = the rendered city (FUN_00472850)
          renderCityBg(currentCity);
          view_->externalBackground = &cityBg_;
        }
        if (currentCity >= 0) view_->textOverride[1] = cityName(currentCity);  // city +0x120
        if (state_ == State::AskPay) {  // widget 3: "%s $%i" (its own text "Du hast", credits +0x3C8)
          const DialogView& v = *view_;
          std::string base;
          for (const auto& w : v.dlg.widgets)
            if (w.id == 3 && !w.texts.empty()) base = w.texts.back();
          view_->textOverride[3] = base + " $" + std::to_string(player.credits);
        }
      }
      break;
    case State::Department:
      shopActive_ = dockActive_ = yardActive_ = meetActive_ = false;
      if (openDialog(departmentFile().c_str())) {
        view_->backgroundFallback = "DLG\\BUYSELL\\BSPODL";
        // SEL_CITY id (1 Passage, 2 Gabriel, 3 Janus, 4 Demeter, 5 / 6 pirates); foreign = not the home city
        const bool foreign = !inHomeCity();
        const std::string city = currentCity >= 0 ? cityName(currentCity) : "";
        if (seaCargo_ && departmentDlg_ == kGMoneyDialog) {  // FUN_004efc50 0xD (as FUN_004f04b0)
          moneyName_.clear();
          moneyAmount_.clear();
          fillMoneyPage();
        } else if (seaCargo_) {  // FUN_004ec240 0xD (trade: FUN_004ed820 0xD, DAT_006433f0 = 2)
          dock_.sea = true;
          dock_.attach(*view_, "", false, 0);
          dockActive_ = true;
          tradeRefresh();
        } else if (departmentDlg_ == shopDialog()) {
          shop_.cityId = citySelId() ? citySelId() : player.lastHome;  // +0x3CC, else +0x3CE (FUN_004f1320)
          shop_.attach(*view_, city, foreign);
          shopActive_ = true;
        } else if (departmentDlg_ == repairDialog()) {
          dock_.sea = false;
          dock_.attach(*view_, city, foreign, citySelId());
          dockActive_ = true;
        } else if (departmentDlg_ == kAgentsDialog) {
          meet_.attach(*view_, city);
          meetActive_ = true;
        } else if (departmentDlg_ == kMoneyDialog) {  // FUN_004f04b0 case 0xD
          moneyName_.clear();
          moneyAmount_.clear();
          fillMoneyPage();
        } else if (departmentDlg_ == kShipyardDialog) {
          yard_.attach(*view_, city, foreign);
          yardActive_ = true;
        }
      }
      break;
    case State::Refinery: {
      const ShipClass c = classes_.empty() ? ShipClass{} : classes_[size_t(player.shipClass)];
      std::string dlg = refinery.own ? RefineryScreens::dialogFor(refScreen_, c.refOwnerDialog, c.refManPlantDialog)
                                     : c.refCustomerDialog;
      if (refRemote_ && refScreen_ == RefineryScreens::Screen::Hub) dlg = "DLG\\MANPL\\OWNBOR_1.DLG";
      if (openDialog(dlg.c_str())) {
        view_->textOverride[401] = refinery.name;                   // refinery name
        view_->textOverride[402] = std::to_string(refinery.level);  // FUN_004fc480: FUN_00516ce0(1)
        view_->textOverride[453] = std::to_string(player.credits);
        if (refinery.own && refScreen_ == RefineryScreens::Screen::Hub)
          view_->textOverride[490] = std::to_string(player.credits);  // OWNERBOR "Deine Credits"
        if (refRemote_ && refScreen_ == RefineryScreens::Screen::Hub && refineryInfoFor) {
          // FUN_00501140: one line per own refinery (+0x54 = 1), its name (+4); cursor on the current one
          std::vector<std::string> names;
          for (int r : refRemoteList_) names.push_back(refineryInfoFor(r).name);
          view_->linesOverride[660] = names;
          view_->lineHighlight[660] = refRemoteSel_;
        }
        view_->textOverride[712] = refinery.owner;                  // owner (player / city)
        {  // DLG default e.g. "Stadt:Passage": its label up to ':' (the edition's language) + the city
          std::string label;
          for (const Widget& w : view_->dlg.widgets)
            if (w.id == 713 && !w.texts.empty()) label = w.texts.front().substr(0, w.texts.front().find(':') + 1);
          view_->textOverride[713] = refinery.city.empty() ? "" : label + refinery.city;
        }
        // runtime widgets not filled yet: messages, descriptions, prices, rank; hub: towers, transport, account
        for (int id : {765, 303, 601, 602, 603, 604, 605, 606, 714, 704}) view_->hidden.insert(id);
        if (refScreen_ == RefineryScreens::Screen::Messages) view_->hidden.erase(704);  // refmess: EDIT "Schreibe Nachricht"
        if (refinery.own && refScreen_ == RefineryScreens::Screen::Map) {
          // FUN_0050ecc0 0xD: per city "%s:" (652 + 10 i) and "%ld %s" distance / 100 with text 60 "m" (653 + 10 i)
          for (int i = 0; i < 4; ++i) {
            const float dx = refinery.cities[size_t(i)][0] - refinery.x, dz = refinery.cities[size_t(i)][1] - refinery.z;
            // FUN_00576028(ECX = refinery +0x10 - city +0, EDX = refinery +0x14 - city +4): 2D length to the city's
            // rectangle corner (asm 0x50ee61)
            const long d = long(std::sqrt(dx * dx + dz * dz));
            view_->textOverride[652 + 10 * i] = cityNameBySel(i + 1) + ":";
            view_->textOverride[653 + 10 * i] = std::to_string(d / 100) + " " + catalog_.text(60);
          }
        }
        if (refinery.own) {
          refUi_.activeLevel = refinery.level;
          refUi_.online = online;
          refUi_.ownUpgradePrices = &player.refinery(refinery.index).upgradePrices;  // +0x128..
          refUi_.priceEdit = -1;
          if (online && refScreen_ == RefineryScreens::Screen::Hub) stockRequests.push_back(refinery.index);  // 0x4C
          refUi_.attach(*view_, refScreen_, player.refinery(refinery.index).eco);
          if (refScreen_ == RefineryScreens::Screen::Hub) fillRefineryHub();
          if (refScreen_ == RefineryScreens::Screen::Messages) {  // FUN_005038f0 0x0D: list 501 (0x1F5)
            if (mailboxOf_ != refinery.index) {
              mailbox_.clear();
              mailMarked_.clear();
              mailboxOf_ = refinery.index;
            }
            if (online) mailboxRequests.push_back(refinery.index);  // 0x62 FUN_004ad0b0(0x32)
            fillMailbox();
          }
        } else {  // customer screen FUN_0050c9c0: produced pieces +0x144 of a foreign refinery are only filled by the
                  // network (FUN_004ad220); offline the list stays empty
          foreignEco_ = {};
          // online the screen opens only after the server's answer (DAT_006427fc), its pieces came first
          if (customerProducedOf_ == refinery.index) foreignEco_.produced = customerProduced_;
          refUi_.cityOwned = !refinery.city.empty();
          refUi_.activeLevel = refinery.level;
          refUi_.online = online;
          refUi_.stockTotal = -1;  // until the server's 0x5E of this refinery
          refUi_.customerAccount = 0;
          refUi_.upgradePricesKnown = online && visitPrices_.first == refinery.index;  // 0x83 (FUN_004a82e0)
          if (refUi_.upgradePricesKnown) refUi_.upgradePrices = visitPrices_.second;
          for (int& v : refUi_.regulators) v = 0;
          if (online && visitingRef_ != refinery.index && !refRemote_) {  // FUN_004ad2b0: 0x79 byte 4 = 1
            refineryVisits.push_back({refinery.index, true});
            visitingRef_ = refinery.index;
          }
          refUi_.attach(*view_, RefineryScreens::Screen::Customer, foreignEco_);
          applySellInfo();
        }
      }
      break;
    }
    case State::Navigation:
      if (nav.dormant) {  // GO_DORM.DLG: question 20/21, or the depth warning 29..34 (FUN_004d6e30 case 0xd)
        if (openDialog("DLG\\NAVIG\\GO_DORM.DLG")) {
          for (int id = 20; id <= 35; ++id) view_->hidden.insert(id);
          for (int id : nav.tooDeep ? std::vector<int>{29, 30, 31, 32, 33, 34} : std::vector<int>{20, 21}) view_->hidden.erase(id);
        }
        break;
      }
      if (openDialog(nav.camera ? "DLG\\NAVIG\\PHOTO.DLG"
                     : nav.teleport ? "DLG\\NAVIG\\TELEPORT.DLG" : "DLG\\NAVIG\\AUTOPILO.DLG")) {
        if (nav.camera) {
          view_->textOverride[32] = cameraAddName;
          if (nav.newCamera || nav.cameras.empty()) view_->focusInput = 32;  // FUN_004d60b0 case 0x13
        } else {
          view_->textOverride[26] = navHeightText_;
        }
        if (nav.teleport) {
          view_->hidden.insert(27);  // English label
          refreshTeleportInfo();
        }
        setCameras(nav.cameras);
        if (!nav.teleport && !nav.camera) {
          // FUN_004d97d0 case 0xD: 36 = text 67 "AN" / 68 "AUS" (autopilot +0x30C); the camera list opens when a photo
          // was chosen before (DAT_006432b8) and no point is set, otherwise the height input (FUN_004daf70)
          view_->textOverride[36] = catalog_.text(nav.autopilotOn ? 67 : 68);
          setNavListView(navPhotoIdx_ != 0 && !nav.navSet);
        }
      }
      break;
    case State::Options: {
      static const char* kDlg[] = {"DLG\\OPTIONS\\OPTIONS.DLG", "DLG\\OPTIONS\\PERIPH.DLG", "DLG\\OPTIONS\\MUS_SOU.DLG",
                                   "DLG\\OPTIONS\\GRAPHIC.DLG", "DLG\\OPTIONS\\KEY_SET\\KEY_SET.DLG"};
      openDialog(kDlg[optionsPage_]);
      if (optionsPage_ == 2) {
        audioBackup_ = audio;
        comboOpen_ = 0;  // combo 16 = sound setting DAT_0060f2a8 (FUN_004cd540: FUN_00567650(filter + 1))
      }
      if (optionsPage_ == 1) periphOpen();  // FUN_004cf520 0x0D
      if (optionsPage_ == 4) {  // FUN_00462fb0 0xD
        comboOpen_ = 0;
        keySetOpen();
      }
      if (optionsPage_ == 3) {
        graphicsBackup_ = graphics;
        // FUN_004ce070 start: greyed duplicates 15 / 21 hidden, and the mapping row (label 13, combo 14 disabled) too
        comboOpen_ = 0;
        if (view_) for (int id : {13, 14, 15, 21}) view_->hidden.insert(id);
        if (view_ && !screenChoices.empty()) {  // A316: the other sizes as further lines of the list (20)
          // with the scroller of the key scheme list (KEY_SET.DLG combo 2: DLG\arrdu, arrdd, slided); the three rows
          // of the original stay
          std::vector<int> sf;
          std::vector<std::string> si;
          if (auto ks = loadDialog(vfs_, "DLG\\OPTIONS\\KEY_SET\\KEY_SET.DLG", nullptr))
            for (const Widget& k : ks->widgets)
              if (k.tag == 'j' && k.id == 2) { sf = k.scrollFields; si = k.scrollImages; }
          for (Widget& w : view_->dlg.widgets)
            if (w.tag == 'j' && w.id == 20 && w.texts.size() >= 2) {
              for (const ScreenChoice& c : screenChoices) w.texts.push_back(c.line);
              if (w.scrollFields.empty()) { w.scrollFields = sf; w.scrollImages = si; }
            }
        }
      }
      break;
    }
    case State::World:
    case State::Quit:
      view_.reset();
      break;
  }
  if (s == State::Department || s == State::Refinery) startDescribe();  // handler 0xD (vtable +4 with 1001..1003)
}

void FrontEnd::mapToWorld(int px, int py, float& x, float& z) {
  // FUN_004a1870 (click relative to the map widget) + FUN_004a0d70 (map size +0xC / +0x10 = 450 x 450):
  // x = (px - W/2) * 0x400000 / W, z = (H/2 - py) * 0x400000 / H, integer (truncated toward zero)
  constexpr int W = 450, H = 450;
  x = float((px - W / 2) * 0x400000 / W);
  z = float((H / 2 - py) * 0x400000 / H);
}

void FrontEnd::worldToMap(float x, float z, int& px, int& py) {
  const int col = (int(std::floor(x / 4096.0f)) + 512) & 1023, row = (512 - int(std::floor(z / 4096.0f)) - 1) & 1023;
  px = col * 450 / 1024;
  py = row * 450 / 1024;
}

void FrontEnd::openNavMsg(int code, const std::string& arg) {
  auto d = loadDialog(vfs_, "DLG\\NAVIG\\VAR_DLG.DLG");
  if (!d) return;
  navMsg_ = std::make_unique<NavMsg>();
  navMsg_->code = code;
  navMsg_->arg = arg;
  DialogView& v = navMsg_->view;
  v.dlg = std::move(*d);
  // FUN_004d7560 event 0x0D: a message (code < 0x21, 0x2D, 0x31) hides button 11 (Abbrechen), a question the grey
  // picture 10; all texts 0x14..0x36 hidden, then 0x14 alone, code..code+3 (codes outside 0x15..0x18 below 0x2D) or
  // code..code+1, plus 0x33/0x34 (0x17), 0x35 (0x15), 0x36 (0x31)
  const bool info = code < 0x21 || code == 0x2d || code == 0x31;
  v.hidden.insert(info ? 11 : 10);
  for (int id = 0x14; id < 0x37; ++id) v.hidden.insert(id);
  auto show = [&](int id) { v.hidden.erase(id); };
  if (code == 0x14) show(0x14);
  else if ((code < 0x15 || code > 0x18) && code < 0x2d) for (int id = code; id < code + 4; ++id) show(id);
  else for (int id = code; id < code + 2; ++id) show(id);
  if (code == 0x17) { show(0x33); show(0x34); }
  else if (code == 0x15) show(0x35);
  else if (code == 0x31) show(0x36);
  // the argument is appended as "%s %s" to the text widget of the code (leading spaces of its text removed)
  int target = 0;
  switch (code) {
    case 0x15: target = 0x35; break;
    case 0x17: target = 0x34; break;
    case 0x19: target = 0x1c; break;
    case 0x1d: target = 0x20; break;
    case 0x25: target = 0x27; break;
    case 0x31: target = 0x36; break;
    default: break;
  }
  if (target && !arg.empty())
    for (const Widget& w : v.dlg.widgets)
      if (w.id == target) {
        std::string t = w.texts.empty() ? "" : w.texts[0];
        t.erase(0, t.find_first_not_of(' ') == std::string::npos ? t.size() : t.find_first_not_of(' '));
        v.textOverride[target] = t + " " + arg;
      }
}

void FrontEnd::closeNavMsg(int id) {
  if (!navMsg_) return;
  const int code = navMsg_->code;
  navMsg_.reset();
  navMsgPressed_ = -1;
  // TELEPORT FUN_004db770 event 0x2E: the dangerous-depth question (0x29) answered with Ok (DAT_0062009c == 6) jumps
  // without the credits check and without paying (y = height + ground, FUN_004c2e70); the 2000 ms timer
  // FUN_004997a0 for 0x17/0x1D/0x29 only triggers redraws (OpenSARAC redraws every frame)
  if (nav.teleport && code == 0x29 && id == 6) {
    nav.height = navHeightValue_;
    teleportConfirmed = true;
    enter(State::World);
  }
  if (!nav.teleport && !nav.camera && !nav.dormant) {
    // AUTOPILO FUN_004d97d0 event 0x2E: 0x14 ("no photos") releases button 8; the questions 0x21 (depth) / 0x25
    // (city) answered with Ok press "Ok" (6) again - the answered flag skips that check -, otherwise both flags clear
    if (code == 0x14 && view_) view_->selected = navListView_ ? 8 : -1;
    if (code == 0x21 || code == 0x25) {
      if (id == 6) autopilotOk();
      else navAskedDepth_ = navAskedCity_ = false;
    }
  }
}

void FrontEnd::commitNavHeight(int key) {
  // FUN_004db770 / FUN_004d97d0 case 0x25 (not for Esc 0x1B): digits -> value = atol, field rewritten "%ld", lines
  // refreshed; otherwise (key != 0) OK box 613 and value 10 (TELEPORT) / 20 (AUTOPILO) (the field keeps its text)
  if (key == kKeyEscape) return;
  bool digits = true;
  for (char c : navHeightText_)
    if (c != ' ' && !(c >= '0' && c <= '9')) digits = false;
  if (digits) {
    navHeightValue_ = std::atoi(navHeightText_.c_str());
    navHeightText_ = std::to_string(navHeightValue_);
    if (view_) view_->textOverride[26] = navHeightText_;
    if (nav.teleport) refreshTeleportInfo();
    else refreshAutopilotInfo();
  } else if (key != 0) {
    showOkBox(catalog_.text(613));
    navHeightValue_ = nav.teleport ? 10 : 20;
  }
}

// FUN_004d9390 in integer arithmetic: target wrapped to the nearest torus copy (FUN_004c47c0 / FUN_004c4840),
// course from the horizontal vector (|v| < 50 -> v * 50, normalised to 1024 by FUN_005536d0 / FUN_00575e98, angle
// FUN_0047b1a0(z) = 0x100 - asin table, x < 0 -> 0x400 - angle, * 360 / 1024, 360 -> 0; none for |v| = 0); distance
// = FUN_00575e72(dx, h * 100 + ground - y, dz) / 100 m; cost = distance / 10 (FUN_004d9370)
FrontEnd::TeleportLine FrontEnd::teleportLine(int h) const {
  const int g = int(nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY);
  return sarac::teleportLine(int(nav.playerX), int(nav.playerY), int(nav.playerZ), int(nav.navX), int(nav.navZ), g, h,
                             nav.worldW, nav.worldD);
}

void FrontEnd::navDepthLines() {
  // FUN_004d8940: 30 depth (61 + " -", or " %ld m" = (sea + (300 - h) * 100 - ground) / 100 for a target with h >= 4
  // within the allowed maximum (sea - ground + 0x733C) / 100), 29 height (62 + " %ld m") only with ECX
  // (DAT_0064328c: AUTOPILO camera-list view; TELEPORT: camera chosen)
  if (!view_) return;
  const float g = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
  const int h = navHeightValue_;
  std::string depth = catalog_.text(61);
  if (nav.navSet && nav.ground && h >= 4 && h <= int(((nav.sea - g) + 0x733c) / 100))
    depth += " " + std::to_string(int((nav.sea + float(300 - h) * 100.0f - g) / 100)) + " " + catalog_.text(60);
  else
    depth += " -";
  view_->textOverride[30] = depth;
  if (nav.teleport ? nav.camera : navListView_)
    view_->textOverride[29] = catalog_.text(62) + " " + std::to_string(h) + " " + catalog_.text(60);
}

void FrontEnd::refreshTeleportInfo() {
  // FUN_004d9390: 31 course (text 63 + " %d " + 66), 32 distance (64 + " %ld " + 60, 3D in m), 35 cost (375 + ": " +
  // 366 "%ld Credits", distance / 10 = FUN_004d9370); without a target only the labels; 29/30 FUN_004d8940
  if (!view_) return;
  navDepthLines();
  const int h = navHeightValue_;
  const TeleportLine tl = teleportLine(h);
  std::string course = catalog_.text(63);
  if (nav.navSet && tl.course >= 0) course += " " + std::to_string(tl.course) + " " + catalog_.text(66);
  view_->textOverride[31] = course;
  view_->textOverride[32] =
      nav.navSet ? catalog_.text(64) + " " + std::to_string(tl.distance) + " " + catalog_.text(60) : catalog_.text(64);
  std::string cost = catalog_.text(375) + ": ";
  if (nav.navSet) {
    char buf[64];
    std::snprintf(buf, sizeof buf, catalog_.text(366).c_str(), long(tl.cost));
    cost += buf;
  }
  view_->textOverride[35] = cost;
  char cred[96];  // FUN_004db770: sprintf(DAT_00643218, text 284 "Deine Credits: %ld", credits) -> STATIC_TEXT 36
  std::snprintf(cred, sizeof cred, catalog_.text(284).c_str(), long(player.credits));
  view_->textOverride[36] = cred;
}

void FrontEnd::refreshAutopilotInfo() {
  // FUN_004d8940 (29/30) + FUN_004d8e80 (31..33); without a point (DAT_006432b4) only the labels 63 / 64 / 65
  if (!view_) return;
  navDepthLines();
  std::string course = catalog_.text(63), dist = catalog_.text(64), time = catalog_.text(65);
  if (nav.navSet) {
    const int h = navHeightValue_;
    const TeleportLine tl = teleportLine(h);  // same course / 3D distance as FUN_004d9390 (FUN_004c47c0 wrap)
    const int px = int(nav.playerX), py = int(nav.playerY), pz = int(nav.playerZ);
    int tx = int(nav.navX), tz = int(nav.navZ);
    if (tx - px > nav.worldW / 2) tx -= nav.worldW;
    else if (tx - px < -(nav.worldW / 2)) tx += nav.worldW;
    if (tz - pz > nav.worldD / 2) tz -= nav.worldD;
    else if (tz - pz < -(nav.worldD / 2)) tz += nav.worldD;
    const int len = fx::length2(tx - px, tz - pz);  // local_c0 (before the * 50 of short vectors)
    const int crs = tl.course >= 0 ? tl.course : 0;
    if (tl.course >= 0) course += " " + std::to_string(tl.course) + " " + catalog_.text(66);
    dist += " " + std::to_string(tl.distance) + " " + catalog_.text(60);
    // own heading: FUN_0047b1a0(forward z +0x88), forward x +0x80 < 0 -> 0x400 - a, * 360 / 1024, 360 -> 0
    int own = fx::acos1024(nav.fwdZ);
    if (nav.fwdX < 0) own = 0x400 - own;
    own = own * 0x168 / 1024;
    if (own == 0x168) own = 0;
    int turn = std::abs(own - crs);
    if (turn > 0xb4) turn = 0x168 - turn;
    int t = turn / 10 + 5;  // s: 10 degrees per second + 5 (asm 0x4d91c6)
    bool stars = false;
    if (len > 4000) {
      // speed: FUN_004bc370(+0x230) (full throttle), or the current throttle +0x15C when the running autopilot (no
      // new point in this screen) is in phase 4 (throttle 0 -> no travel time); 0 cm/s -> "*****"
      int v = -1;
      if (nav.autopilotOn && !navNewPoint_ && nav.apPhase == 4) { if (nav.throttle != 0) v = nav.vThrottle; }
      else v = nav.vFull;
      if (v == 0) stars = true;
      else if (v > 0) t += len / v;
    }
    if (stars) {
      time += "*****";
    } else {
      if (nav.moving && !nav.autopilotOn) t += 15;  // +0x154 != 0 without autopilot: stop first
      const int g = int(nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY);
      t += std::abs(h * 100 + g - py) / 2000;  // height difference at 20 m/s
      char buf[64];
      std::snprintf(buf, sizeof buf, " %d%s %02d%s", t / 60, catalog_.text(69).c_str(), t % 60, catalog_.text(70).c_str());
      time += buf;
    }
  }
  view_->textOverride[31] = course;
  view_->textOverride[32] = dist;
  view_->textOverride[33] = time;
}

void FrontEnd::setNavListView(bool on) {
  // FUN_004daf70: list view (ECX 1) shows 34 "Wähle Foto:", the photo list 35, 7 "Betrachte" and the height line 29,
  // hides the input 26 with its labels 27/28 and the hint 38/39; button 8 drawn pressed (+0x34 = 1); without a
  // point the last chosen photo DAT_006432b8 is selected (FUN_00566400). ECX 0: the reverse, input = "%ld" height.
  if (!view_) return;
  navListView_ = on;
  for (int id : {34, 35, 7, 29}) on ? (void)view_->hidden.erase(id) : (void)view_->hidden.insert(id);
  for (int id : {26, 27, 28, 38, 39}) on ? (void)view_->hidden.insert(id) : (void)view_->hidden.erase(id);
  view_->selected = on ? 8 : -1;
  if (on) {
    if (view_->focusInput == 26) view_->focusInput = -1;
    if (!nav.navSet && navPhotoIdx_ >= 1 && navPhotoIdx_ <= int(nav.cameras.size())) {
      selectedCamera = navPhotoIdx_ - 1;
      view_->lineHighlight[35] = selectedCamera;
    }
  } else {
    navHeightText_ = std::to_string(navHeightValue_);
    view_->textOverride[26] = navHeightText_;
  }
  refreshAutopilotInfo();
}

namespace {
// FUN_00422590 (ECX x0, EDX w, z0, d, p, q): a point strictly inside the rectangle, or the segment p-q crossing one of
// its four sides between the corners (sign change of the cross products, doubles)
bool segmentHitsRect(int x0, int w, int z0, int d, const int p[2], const int q[2]) {
  if (x0 < p[0] && p[0] < x0 + w && z0 < p[1] && p[1] < d + z0) return true;
  if (x0 < q[0] && q[0] < x0 + w && z0 < q[1] && q[1] < d + z0) return true;
  const double ddx = double(q[0] - p[0]), ddz = double(q[1] - p[1]);
  auto sides = [](double a, double b) { return (a > 0 && b < 0) || (a < 0 && b > 0); };
  for (const int xs : {x0, x0 + w})
    if ((p[0] < xs && xs < q[0]) || (xs < p[0] && q[0] < xs)) {
      const double base = double(xs - p[0]) * ddz;
      if (sides(base - double(z0 - p[1]) * ddx, base - double(z0 + d - p[1]) * ddx)) return true;
    }
  for (const int zs : {z0, z0 + d})
    if ((p[1] < zs && zs < q[1]) || (zs < p[1] && q[1] < zs)) {
      const double base = ddx * double(zs - p[1]);
      if (sides(double(x0 - p[0]) * ddz - base, double(x0 + w - p[0]) * ddz - base)) return true;
    }
  return false;
}

// FUN_00421e30 (ECX city): both points clamped to the world (+-W/2, +-D/2); a way over the world edge (|dx| > W/2)
// is split at the edge (crossing point by linear interpolation, __ftol) and the rest tested from the opposite edge
bool wayHitsCity(const FrontEnd::NavInfo::CityRect& c, const int p0[2], const int q0[2], int W, int D) {
  const int hw = W >> 1, hd = D >> 1;
  int p[2] = {std::clamp(p0[0], -hw, hw), std::clamp(p0[1], -hd, hd)};
  int q[2] = {std::clamp(q0[0], -hw, hw), std::clamp(q0[1], -hd, hd)};
  const bool b1 = hw < p[0] - q[0];
  if (b1) q[0] += W;
  const bool b2 = hw < q[0] - p[0];
  if (b2) q[0] -= W;
  const bool b3 = hd < p[1] - q[1];
  if (b3) q[1] += D;
  const bool b4 = hd < q[1] - p[1];
  if (b4) q[1] -= D;
  int zE = q[1], xE = q[0];
  if (b1 && p[0] != q[0]) zE = int(double(hw - p[0]) * double(q[1] - p[1]) / double(q[0] - p[0])) + p[1];
  if (b2 && p[0] != q[0]) zE = p[1] - int(double(hw + p[0]) * double(q[1] - p[1]) / double(q[0] - p[0]));
  if (b3 && p[1] != q[1]) xE = int(double(hd - p[1]) * double(q[0] - p[0]) / double(q[1] - p[1])) + p[0];
  if (b4 && p[1] != q[1]) xE = p[0] - int(double(hd + p[1]) * double(q[0] - p[0]) / double(q[1] - p[1]));
  auto hit = [&](const int a[2], const int b[2]) { return segmentHitsRect(c.x, c.w, c.z, c.d, a, b); };
  if ((b1 || b2) && (!b4 || -hd <= zE) && (!b3 || zE <= hd)) {
    const int e[2] = {b1 ? hw : -hw, zE}, o[2] = {b1 ? -hw : hw, zE};
    return hit(p, e) || wayHitsCity(c, o, q0, W, D);
  }
  if (b3 || b4) {
    const int e[2] = {xE, b3 ? hd : -hd}, o[2] = {xE, b3 ? -hd : hd};
    return hit(p, e) || wayHitsCity(c, o, q0, W, D);
  }
  return hit(p0, q0);
}
}  // namespace

void FrontEnd::autopilotOk() {
  // FUN_004d97d0 case 0x1D button 6 (the AOL check FUN_004c4b60 needs DAT_00639768 - never in the single player)
  if (nav.silent) { showOkBox(catalog_.text(118) + "\n" + catalog_.text(125)); return; }  // "%s\n%s" 0x5CEC2C
  auto close = [this] { enter(State::World); };
  if (!nav.navSet) { close(); return; }  // DAT_006432b4 = 0
  if (nav.autopilotOn && !navNewPoint_ && navHeightAtOpen_ == navHeightValue_) { close(); return; }
  for (char c : navHeightText_)  // FUN_0057afb8: a non-digit (spaces allowed) -> OK box 613, height 20
    if (c != ' ' && !(c >= '0' && c <= '9')) { showOkBox(catalog_.text(613)); navHeightValue_ = 20; return; }
  const int h = std::atoi(navHeightText_.c_str());  // FUN_0057925b (atol)
  navHeightValue_ = h;
  if (h < 4) { openNavMsg(0x17, "4"); return; }  // " %d" 0x5CEC4C
  const float g = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
  const int maxH = int(((nav.sea - g) + 0x733c) / 100);
  if (maxH < h) { openNavMsg(0x19, std::to_string(maxH)); return; }
  const float d = nav.sea + float(300 - h) * 100.0f - g;  // water depth below the target, 5000..390000 (DAT_005c718c)
  if ((d > 390000.0f || d < 5000.0f) && !navAskedDepth_) {
    if (!navAskedCity_) { navAskedDepth_ = true; openNavMsg(0x21, ""); return; }
  } else if (!navAskedCity_) {
    const int p[2] = {int(nav.playerX), int(nav.playerZ)}, q[2] = {int(nav.navX), int(nav.navZ)};
    for (const NavInfo::CityRect& c : nav.cityRects)  // DAT_00639700[0..5]: the way through a city -> question 0x25
      if (wayHitsCity(c, p, q, nav.worldW, nav.worldD)) { navAskedCity_ = true; openNavMsg(0x25, c.name); return; }
  }
  // y = height * 100 + ground; a running autopilot keeps going when the point did not change (DAT_00643280..88)
  if (nav.autopilotOn && nav.navX == navX0_ && nav.navZ == navZ0_ && h == navHeightAtOpen_) { close(); return; }
  nav.height = h;
  navConfirmed = true;  // FUN_004c5830
  close();
}

void FrontEnd::setCameras(const std::vector<Player::Camera>& c) {
  nav.cameras = c;
  if (!view_) return;
  std::vector<std::string> names;
  for (const auto& cam : c) names.push_back(cam.name);
  const int list = nav.camera ? 21 : nav.teleport ? 34 : 35;  // "Wähle Foto:" lists
  view_->linesOverride[list] = names;
  view_->lineScroll[list] = 0;
  if (selectedCamera >= int(c.size())) selectedCamera = -1;
  view_->lineHighlight[list] = selectedCamera;
  if (nav.camera) {  // 7 "Betrachte" / 9 "Lösche" only with cameras (FUN_004d60b0 case 0x1d)
    if (c.empty()) { view_->hidden.insert(7); view_->hidden.insert(9); }
    else { view_->hidden.erase(7); view_->hidden.erase(9); }
  }
}

void FrontEnd::openNavigation(const NavInfo& n) {
  selectedCamera = -1;
  cameraAddRequested = false;
  cameraDeleteRequested = cameraViewRequested = -1;
  cameraAddName.clear();
  nav = n;
  navConfirmed = false;
  teleportConfirmed = false;
  navHeightText_ = std::to_string(n.height);
  navHeightValue_ = n.height;
  if (!n.teleport && !n.camera && !n.dormant) {
    nav.navSet = n.worldNavSet;  // +0x308 / +0x314 / +0x31C (a point clicked before switching screens is dropped)
    nav.navX = n.worldNavX;
    nav.navZ = n.worldNavZ;
    nav.height = n.worldHeight;
    // FUN_004d97d0 case 0xD: DAT_00643210 = (target y - ground) / 100 with a point (+0x308), else 20; the flags
    // DAT_00643298 / DAT_006432a4 / DAT_006431fc cleared, the point kept in DAT_00643280..88
    navHeightValue_ = nav.navSet ? nav.height : 20;
    navHeightText_ = std::to_string(navHeightValue_);
    navHeightAtOpen_ = nav.navSet ? navHeightValue_ : -1;
    navNewPoint_ = navAskedDepth_ = navAskedCity_ = false;
    navListView_ = false;
    navX0_ = nav.navX;
    navZ0_ = nav.navZ;
  }
  navMsg_.reset();
  enter(State::Navigation);
}

void FrontEnd::enterOutpost(int index, int kind, int ownerSelId) {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY id -> world city index
  currentOutpost = index;
  outpostOwner_ = ownerSelId;
  leaveOutpostRequested = false;
  currentCity = ownerSelId >= 1 && ownerSelId <= 6 ? kWorld[ownerSelId] : -1;
  departmentDlg_ = kind == 1 ? shopDialog() : repairDialog();
  // FUN_0047a280 -> FUN_004f0d20(ECX upgrade, EDX repair): kind 2 (0, 1), kind 3 (1, 0)
  if (kind == 2) { dock_.allowUpgrade = false; dock_.allowRepair = true; }
  if (kind == 3) { dock_.allowUpgrade = true; dock_.allowRepair = false; }
  enter(State::Department);
}

int FrontEnd::describedType() const {
  if (state_ == State::Department && shopActive_) return shop_.selectedItemId();
  if (state_ == State::Department && dockActive_) return dock_.selectedItemId();
  if (state_ == State::Refinery) return refUi_.describedItem();
  return -1;
}

bool FrontEnd::describe(int type) {  // FUN_00464d30 -> vtable +4 FUN_00464ea0
  const auto h = catalog_.itemHelp.find(type);
  if (h == catalog_.itemHelp.end() || !view_) return false;
  if (const CatalogItem* it = catalog_.find(type); it && it->artifact != CatalogItem::Artifact::None) {
    bool decoder = false;  // FUN_00416cf0: artifacts (type class 10) only with an ALIEN_DECODER in the cargo
    for (int id : player.cargo)
      if (const CatalogItem* d = catalog_.find(id); d && d->keyword == "ALIEN_DECODER") decoder = true;
    if (!decoder) return false;
  }
  const Widget* box = nullptr;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == 765 && w.tag == 'i') box = &w;
  const Font* f = box ? ui_.fontId(box->fontHeight ? box->fontHeight : 13) : nullptr;
  if (!f) return false;
  // width: list box +0x14 - scroll bar (FUN_0055bfb0(-1) +0x14) - 3
  const auto sb = ui_.scrollBar(*view_, 765);
  const int limit = box->w - (sb ? sb->width() : 0) - 3;
  describeLines_ = wrapItemHelp(h->second, [f](const std::string& t) { return f->textWidth(t); }, limit);
  view_->linesOverride[765] = describeLines_;
  view_->lineScroll[765] = 0;
  return true;
}

void FrontEnd::startDescribe() {
  describe_ = false;
  describeLines_.clear();
  describeSel_ = describedType();
  if (state_ != State::Department) return;
  const int idx = shopActive_ ? 1001 : dockActive_ ? (seaCargo_ ? 1003 : 1002) : 0;
  if (idx) describe_ = describe(idx);
}

bool FrontEnd::sonarWidget(int& x, int& y, int& w, int& h) {
  if (!view_ || view_->hidden.count(399) || !debugWidgetRect(399, x, y, w, h)) return false;
  x += 1;  // FUN_004447f0: +0x14 = x + 1, +0x18 = y + 1, +0x1C = (w - 2) & ~3, +0x20 = h - 2
  y += 1;
  w = (w - 2) & ~3;
  h -= 2;
  return w > 0 && h > 0;
}

void FrontEnd::setProxiLamp(bool on) {
  if (!view_) return;
  if (on) view_->down.insert(398);
  else view_->down.erase(398);
}

void FrontEnd::describeKey() {
  if (!view_ || !(state_ == State::Department && (shopActive_ || dockActive_)) && state_ != State::Refinery) return;
  bool has765 = false;
  for (const Widget& w : view_->dlg.widgets) has765 |= w.id == 765;
  if (!has765) return;
  if (describe_) describe_ = false;
  else if (const int t = describedType(); t >= 0) describe_ = describe(t);
  applyDescribe();
}

void FrontEnd::applyDescribe() {
  if (!view_ || !((state_ == State::Department && (shopActive_ || dockActive_)) || state_ == State::Refinery)) return;
  bool has765 = false;
  for (const Widget& w : view_->dlg.widgets) has765 |= w.id == 765;
  if (!has765) return;
  const int sel = describedType();
  if (sel != describeSel_) {  // FUN_004ec240 0x1B: another object selected -> DAT_006433e8 = 0
    describeSel_ = sel;
    describe_ = false;
  }
  const bool shop = state_ == State::Department && shopActive_;
  if (shop && !describe_ && view_->hidden.count(510)) {  // the text was just switched off: device lines back
    view_->hidden.erase(510);
    view_->hidden.erase(511);
    shop_.redraw(*view_);
  }
  if (describe_) {
    if (shop) {  // FUN_004f3830: the price lines only without the text (DAT_006434c0 == 0)
      view_->hidden.insert(510);
      view_->hidden.insert(511);
    }
    view_->hidden.erase(765);
    view_->linesOverride[765] = describeLines_;
    for (int id = 601; id <= 606; ++id) view_->hidden.insert(id);
    view_->hidden.insert(303);  // icon box off (mode 2 asm 0x4eb811; mode 1 0x4eb955, only shown for a selection)
  } else {
    view_->hidden.insert(765);
    // icon box 303 without a description (FUN_004eb7f0, DAT_006433f0 1 = sea, 2 = dock): at sea it is hidden first
    // (asm 0x4eb955) and shown only for a selected object (FUN_004eb330 -> FUN_004eb2f0(303, 1), asm 0x4eba52); in
    // the dock and the shop it stays visible. The refinery screens keep their own setting (refinery_ui).
    if (state_ == State::Department && !licence_) {  // the licence window hides 303 itself (kLicenceHidden)
      if (dockActive_ && seaCargo_ && !dock_.hasSelectedObject()) view_->hidden.insert(303);
      else view_->hidden.erase(303);
    }
  }
  // 831 / 832 "Drücke F11 ..." while describing or when the selected type has a section (FUN_00464bf0)
  const bool hint = describe_ || (sel >= 0 && catalog_.itemHelp.count(sel));
  for (int id : {831, 832}) {
    if (hint) view_->hidden.erase(id);
    else view_->hidden.insert(id);
  }
}

void FrontEnd::openCargoAtSea() {  // FUN_004785b0
  departmentDlg_ = classes_.empty() ? std::string("dlg\\cargo\\cargo24.dlg") : classes_[size_t(player.shipClass)].cargoDialog;
  seaCargo_ = true;
  enter(State::Department);
}

void FrontEnd::pricesChanged() {
  if (!view_ || state_ != State::Department) return;
  if (shopActive_) shop_.redraw(*view_);
  if (dockActive_) dock_.redraw(*view_);
  if (yardActive_) yard_.redraw(*view_);
}

void FrontEnd::openTradeAtSea(const TradeLink& l) {  // FUN_00478670 -> FUN_00435070(FUN_004ed820)
  tradeLink_ = l;
  if (l.trade)  // money.dat FUN_004c3430(partner name +0x294, ...) for given / taken items and credits
    l.trade->onMoney = [this, name = l.partnerName](const std::string& b, int kind, int unit, int qty, int sum) {
      addMoneyRecord(name, b, kind, unit, qty, sum);
    };
  tradeAmount_.clear();
  tradeSay_.clear();
  departmentDlg_ = classes_.empty() ? std::string("dlg\\cargo\\transf24.dlg")
                                    : classes_[size_t(player.shipClass)].transferDialog;
  seaCargo_ = true;
  tradeScreen_ = true;
  enter(State::Department);
}

// FUN_004ed820 display: the own held item through the dry dock display (303 / 304 / 601..), the partner's item
// (DAT_0064335c: 503 icon, 504 name) or his credits (DAT_006433e4), credits 453 / 354, the trade room 401
// (FUN_004ef190: "%s : %s", or the text alone without a sender), marks (vtable +0x138) as OBJECT\ICO\GALKA
void FrontEnd::tradeRefresh() {
  if (!tradeScreen_ || !view_ || state_ != State::Department || !tradeLink_.trade) return;
  Trade& t = *tradeLink_.trade;
  if (const int msg = t.takeMessage()) showOkBox(catalog_.text(msg));  // DLG_G_OK (FUN_004357a0)
  dock_.redraw(*view_);
  view_->widgetIcons.erase(503);
  view_->textOverride[504] = "";
  std::vector<std::string> lines;  // 611..615 like 601..605 (vtable +0xA4 / +0xA8 of the received object)
  if (const auto& pi = t.partnerItem()) {
    if (const CatalogItem* it = catalog_.find(pi->id)) {
      const int st = pi->state == 2 ? 0 : pi->state;  // offered items lie in the cargo (state 0 / 1)
      view_->widgetIcons[503] = "OBJECT\\ICO\\" + (st == 1 && !it->iconRotated.empty() ? it->iconRotated : it->icon);
      view_->textOverride[504] = it->name;
      const int max = it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
      lines = cargo::describe(catalog_, *it, max > 0 ? int((long long)pi->damage * 100 / max) : -1, st, pi->upgrades);
    }
  } else if (t.partnerCredits() > 0) {  // **approximation** A244: the credits as name line, no picture
    view_->textOverride[504] = std::to_string(t.partnerCredits()) + " " + catalog_.text(96);
  }
  for (int i = 0; i < 5; ++i) {
    if (i < int(lines.size())) { view_->textOverride[611 + i] = lines[size_t(i)]; view_->hidden.erase(611 + i); }
    else view_->hidden.insert(611 + i);
  }
  view_->hidden.insert(616);  // partner artifact name (alien font): only with an artifact
  view_->textOverride[453] = std::to_string(player.credits);
  view_->textOverride[354] = view_->focusInput == 354 ? tradeAmount_ : (t.credits() > 0 ? std::to_string(t.credits()) : "");
  view_->textOverride[400] = tradeSay_;
  if (tradeLink_.lines) view_->linesOverride[401] = tradeLink_.lines();
  // **approximation** A244: marked items (vtable +0x138) get the selection mark (dock_.redraw rebuilt the markers)
  for (int b = 0; b < int(player.cargo.size()); ++b)
    if (t.marked(b) && cargo::anchorOf(player, b) == b && b != dock_.selectedAnchor())
      if (const CatalogItem* it = catalog_.find(player.cargo[size_t(b)]))
        view_->markers.push_back({player.ship.bayMask(b), cargo::shapeOf(*it, player.cargoState[size_t(b)]).h,
                                  "OBJECT\\ICO\\GALKA"});
  // buttons wait while a transfer runs (DAT_0064339c)
  for (int id : {241, 242, 243, 247})
    if (t.waiting()) view_->disabled.insert(id);
    else view_->disabled.erase(id);
}

// FUN_004ed820 events 0x1B / 0x1D of the trade buttons; nothing while waiting (DAT_0064339c)
bool FrontEnd::tradeClick(int id) {
  if (!tradeScreen_ || !tradeLink_.trade) return false;
  Trade& t = *tradeLink_.trade;
  if (id == 240) {  // DAT_005d32e0: device in (FUN_004bef40(0, 0)) - undocking closes the trade
    if (t.waiting()) return true;
    if (tradeLink_.undock) tradeLink_.undock();
    tradeScreen_ = false;
    leaveSeaCargo();
    return true;
  }
  if (t.waiting()) return id == 241 || id == 242 || id == 243 || id == 247 || id == 354 || id == 400;
  if (id == 241) t.mark();
  else if (id == 242) t.transfer(player, tradeLink_.now ? tradeLink_.now() : 0);
  else if (id == 243) t.sendAll(player, tradeLink_.now ? tradeLink_.now() : 0);
  else if (id == 247 || id == 354) view_->focusInput = 354;  // FUN_0055c080(0x24): the amount field
  else if (id == 400) view_->focusInput = 400;
  else return false;
  tradeRefresh();
  return true;
}

void FrontEnd::openMoneyAtSea() {  // FUN_00478720 -> FUN_00435070(FUN_004efc50)
  departmentDlg_ = kGMoneyDialog;
  seaCargo_ = true;
  enter(State::Department);
}

void FrontEnd::leaveSeaCargo() {  // FUN_004785f0: DAT_005dbd40 & ~0x102, FUN_00533a50
  dock_.sea = false;
  seaCargo_ = false;
  tradeScreen_ = false;
  enter(State::World);
}

void FrontEnd::leaveDepartment() {
  if (seaCargo_) { leaveSeaCargo(); return; }
  if (player.capsule && currentOutpost < 0 && departmentDlg_ == kShipyardDialog) {  // must buy a SARAC first
    enter(State::Department);
    return;
  }
  if (currentOutpost >= 0) {  // "Verlasse Außenposten": back to the sea
    leaveOutpostRequested = true;
    save();
    enterSea();
    return;
  }
  enter(State::City);
}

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

bool FrontEnd::save() const {
  if (saveDir.empty() || playerName.empty()) return false;
  SaveGame s;
  s.name = playerName;
  s.mode = int(mode);
  s.homeCity = homeCity < 1 ? 2 : homeCity;
  s.player = player;
  s.deviceDamage = player.ship.damageState();
  for (int slot = 0; slot < int(player.ship.slots().size()); ++slot)
    if (const ShipSystems::Armor* a = player.ship.armor(slot)) s.armor.push_back({slot, a->itemId, a->damage, a->upgrades});
  for (int slot = 0; slot < int(player.ship.slots().size()); ++slot)
    if (const ShipSystems::Tank* t = player.ship.tank(slot)) s.tanks.push_back({slot, t->itemId, t->fill, t->damage});
  s.hasTanks = true;
  return writeSave(saveDir / saveFileName(playerName), s);
}

void FrontEnd::enterCity(int c) {
  currentCity = c;
  currentOutpost = -1;
  leaveCityRequested = false;
  if (player.capsule && inHomeCity()) {  // without a SARAC only the shipyard (also after loading a save)
    departmentDlg_ = kShipyardDialog;
    enter(State::Department);
    return;
  }
  leaveAsked_[0] = leaveAsked_[1] = leaveAsked_[2] = 0;  // FUN_004c87c0 with ECX != 0
  // FUN_00471e40; a beacon of this city in the cargo (FUN_004bfc60 / FUN_00416f60) skips the checks
  const int sel = citySelId();
  if (sel > 4) {  // pirate city: without a home city (+0x3C1 == 0) ASK2JOIN (FUN_00476fd0), else straight in
    if (homeCity == 0) enter(State::AskJoin);
    else enterSelDep();
    return;
  }
  const int beacons = cargo::beaconCityMask(player, catalog_);
  if (sel >= 1 && sel <= 4 && sel != homeCity && !((beacons >> (sel - 1)) & 1)) {
    const bool banned = (player.banned >> (sel - 1)) & 1;
    if (homeCity < 1 || homeCity > 4) {
      if (!banned) { enter(State::AskJoin); return; }
      if (player.credits > 9999) { enter(State::AskPay); return; }
    } else if (banned && player.credits > 9999) {
      enter(State::AskPay);
      return;
    }
  }
  enterSelDep();
}

int FrontEnd::citySelId() const {
  static const int kSelId[] = {2, 3, 4, 1, 5, 6};  // world city index -> SEL_CITY id (DAT_00639700 slot + 1)
  return currentCity >= 0 && currentCity < 6 ? kSelId[currentCity] : 0;
}

void FrontEnd::enterSelDep() {  // FUN_00477040: DAT_00642f20 = 3 if banned (no wars in the single player)
  const int sel = citySelId();
  cityLocked_ = sel >= 1 && sel <= 4 && ((player.banned >> (sel - 1)) & 1) &&
                !((cargo::beaconCityMask(player, catalog_) >> (sel - 1)) & 1);
  enter(State::City);
}

void FrontEnd::expel() {
  // FUN_004bfd10(home): ban bit only for the cities 1..4 (+0x3CF), pirates (5 / 6) just lose the membership
  if (homeCity < 1 || homeCity > 6) return;
  if (homeCity <= 4) player.banned |= 1 << (homeCity - 1);
  // "%s %s" (text 110 "aus", city +0x120), then "%s %s" with text 115 "Du wurdest rausgeschmissen" (log + 3 s message)
  lastMessage = catalog_.text(115) + " " + catalog_.text(110) + " " + cityNameBySel(homeCity);
  player.lastHome = homeCity;
  homeCity = 0;
}

void FrontEnd::answerQuestion(bool yes) {
  lastAnswer_ = yes ? 1 : 2;  // DAT_006200b0
  auto cb = std::move(question_);
  question_ = nullptr;
  okBox_.clear();
  if (cb) cb(yes);
}

// FUN_004c87c0 (from the dock click, FUN_004c8a30 event 0x1A): no oxygen (+0x364) 291, no energy (+0x36C) 292,
// hull damage >= 100 % (FUN_00415a60) 293 - each as "%s\n%s" with 560 "Willst Du wirklich die Stadt verlassen?";
// "Ja" marks the check confirmed (2) and goes on, "Nein" resets all three.
void FrontEnd::tryLeaveCity() {
  LifeSupport ls;
  const int checks[3] = {ls.oxygenUnits(player.ship) == 0, ls.energyUnits(player.ship) == 0,
                         player.ship.hullPercent() >= 100};
  static const int kText[3] = {291, 292, 293};
  for (int i = 0; i < 3; ++i)
    if (leaveAsked_[i] < 2 && checks[i]) {
      leaveAsked_[i] = 1;
      showQuestion(catalog_.text(kText[i]) + "\n" + catalog_.text(560), [this, i](bool yes) {
        // FUN_004c8a30 event 0x2E: after an earlier "Verlasse Spiel" question (DAT_00642f3c stays set) a "Ja" ends
        // the city dialog with the stored state 80 (quirk of the original)
        if (yes && quitAsked_) { enter(State::MainMenu); return; }
        if (!yes) { leaveAsked_[0] = leaveAsked_[1] = leaveAsked_[2] = 0; return; }
        leaveAsked_[i] = 2;
        tryLeaveCity();
      });
      return;
    }
  leaveCityRequested = true;
  save();
  enterSea();
}

float FrontEnd::soundGain() const {
  const float m = audio.on[2] ? audio.level[2] / 16.0f : 0.0f;
  return audio.on[0] ? audio.level[0] / 16.0f * m : 0.0f;
}

float FrontEnd::musicGain() const {
  const float m = audio.on[2] ? audio.level[2] / 16.0f : 0.0f;
  return audio.on[1] ? audio.level[1] / 16.0f * m : 0.0f;
}

void FrontEnd::applyAudio() {
  if (mixer_) {
    mixer_->masterVolume = 0.8f * soundGain();
    mixer_->filter = audio.filter;
  }
  if (onMusicVolume) onMusicVolume(musicGain());
}

// sarac.cfh = the 0x9B bytes at DAT_0060f288 (FUN_00427390(1) reads them when the file has exactly 0x9B bytes, else
// FUN_004274b0 writes the current values). FUN_004271c0 (defaults): +0/+1 video mode 3, +2 Detailstufe 1, +6/+A/+E/
// +12/+16 ground / object textures, lights, visual effects, explosions 1, +1A mapping 0, +1E resolution 1 (byte), +1F
// size 5 (byte), +20 0, +21/+25/+29 sound / music / master on 1, +2D/+31/+35 levels 12, +39..+55 0, +59/+5D 1,
// +61 25000, +65/+8B 0, +97 1.7f (all int32 little endian unless noted).
std::array<uint8_t, 0x9B> FrontEnd::defaultConfig() {
  std::array<uint8_t, 0x9B> c{};
  auto put = [&](int o, uint32_t v) { for (int k = 0; k < 4; ++k) c[size_t(o + k)] = uint8_t(v >> (8 * k)); };
  c[0] = 3;
  c[1] = 3;
  for (int o : {2, 6, 0xA, 0xE, 0x12, 0x16}) put(o, 1);
  c[0x1E] = 1;
  c[0x1F] = 5;
  for (int o : {0x21, 0x25, 0x29}) put(o, 1);
  for (int o : {0x2D, 0x31, 0x35}) put(o, 12);
  put(0x59, 1);
  put(0x5D, 1);
  put(0x61, 25000);
  put(0x97, 0x3FD9999A);
  return c;
}

void FrontEnd::loadOptions() {
  if (saveDir.empty()) { applyAudio(); return; }
  std::array<uint8_t, 0x9B> c = defaultConfig();
  std::ifstream f(saveDir / "sarac.cfh", std::ios::binary);
  const bool have = f && f.read(reinterpret_cast<char*>(c.data()), std::streamsize(c.size())) &&
                    f.peek() == std::char_traits<char>::eof();
  if (!have) c = defaultConfig();  // FUN_00427390: another size -> the defaults stay (and are written)
  cfg_ = c;
  auto get = [&](int o) { return int32_t(uint32_t(c[size_t(o)]) | uint32_t(c[size_t(o + 1)]) << 8 |
                                         uint32_t(c[size_t(o + 2)]) << 16 | uint32_t(c[size_t(o + 3)]) << 24); };
  for (int i = 0; i < 3; ++i) {
    audio.on[i] = get(0x21 + 4 * i) != 0;
    audio.level[i] = std::clamp(get(0x2D + 4 * i), 0, 16);
  }
  audio.filter = std::clamp(int(c[0x20]), 0, 2);  // DAT_0060f2a8 (byte)
  GraphicOptions g;
  g.detail = get(2) != 0;
  g.ground = get(6) != 0;
  g.objects = get(0xA) != 0;
  g.lights = get(0xE) != 0;
  g.visual = get(0x12) != 0;
  g.explosions = get(0x16) != 0;
  g.mapping = get(0x1A) != 0;
  g.resolution = std::clamp(int(c[0x1E]), 1, 3);
  g.size = std::clamp(int(c[0x1F]), 1, 5);
  g.screen = graphics.screen;  // A316: not in sarac.cfh (the platform keeps it)
  graphics = g;
  // key scheme (FUN_004719c0): name DAT_0060f2ed = +0x65 (up to +0x97); with +0x5D (DAT_0060f2e5, set in the
  // defaults) GAME.KBD + FUN_00471950, else "<dir><name>.kbdv" - unreadable (e.g. "Default") keeps the linked table.
  // Afterwards +0x5D = 0 and the file is written (FUN_004274b0)
  keySchemeName_.clear();
  for (size_t i = 0x65; i < 0x97 && c[i]; ++i) keySchemeName_ += char(c[i]);
  // joystick flags (FUN_004719c0 0x471a..): +0x5D (first start) switches on what the device offers; else the flags the
  // device cannot serve are cleared. DAT_0063a7c8 (DirectInput ready) is taken as set (**assumption** A181): +0x4D 0,
  // force feedback = device bit 0x40. Afterwards sarac.cfh and periph.cfh are written (FUN_004274b0 / FUN_00427660).
  joyOpts.stick = get(0x3D) != 0;
  joyOpts.rudder = get(0x41) != 0;
  joyOpts.throttle = get(0x45) != 0;
  joyOpts.ff = get(0x49) != 0;
  joyOpts.di = get(0x4D) != 0;
  loadJoyCalib();
  if (get(0x5D) != 0) {
    if (!joyCaps.present) {
      joyOpts.di = joyOpts.ff = joyOpts.stick = false;
    } else {
      joyOpts.stick = true;
      joyOpts.di = false;
      joyOpts.ff = joyCaps.ff;
    }
    joyOpts.rudder = joyCaps.rudder;
    joyOpts.throttle = joyCaps.throttle;
  } else {
    if (joyOpts.stick) {
      if (!joyCaps.present) joyOpts.stick = joyOpts.ff = joyOpts.di = false;
      else if (!joyCaps.ff) joyOpts.ff = false;
    }
    if (joyOpts.rudder && !joyCaps.rudder) joyOpts.rudder = false;
    if (joyOpts.throttle && !joyCaps.throttle) joyOpts.throttle = false;
  }
  if (get(0x5D) != 0) {
    keymap.resetDefaults();
  } else {
    keymap.resetBuiltIn();
    keymap.loadScheme(keySchemeFile(keySchemeName_));
  }
  for (int k = 0; k < 4; ++k) cfg_[size_t(0x5D + k)] = 0;
  saveOptions();
  saveJoyCalib();
  applyAudio();
}

void FrontEnd::toggleDetail() { setDetail(!graphics.detail); }  // key Shift+F1 FUN_004606b0

void FrontEnd::setDetail(int d) {  // dialog case 0x26 (detail = cursor != 1) / FUN_004606b0: the presets
  graphics.detail = d;
  const bool hi = graphics.detail != 0;
  graphics.ground = true;
  graphics.size = 5;
  graphics.objects = graphics.lights = graphics.visual = graphics.explosions = hi;
  graphics.mapping = hi ? 0 : 1;
  graphics.resolution = hi ? 1 : 2;
}

void FrontEnd::lowerResolution() {  // key Shift+F8 FUN_00530570: 1 -> 2 (only at full size) -> 3 -> 1
  if (graphics.resolution == 1 && graphics.size != 5) return;
  if (!graphics.screen.empty()) return;  // A316: the stages belong to 640x480
  graphics.resolution = graphics.resolution % 3 + 1;
}

void FrontEnd::reloadSchemeName() {  // FUN_00427390(1): DAT_0060f288 from sarac.cfh, another size -> written
  if (saveDir.empty()) return;
  std::array<uint8_t, 0x9B> c{};
  std::ifstream f(saveDir / "sarac.cfh", std::ios::binary);
  if (!(f && f.read(reinterpret_cast<char*>(c.data()), std::streamsize(c.size())) &&
        f.peek() == std::char_traits<char>::eof())) {
    saveOptions();
    return;
  }
  keySchemeName_.clear();
  for (size_t i = 0x65; i < 0x97 && c[i]; ++i) keySchemeName_ += char(c[i]);
}

bool FrontEnd::saveOptions() const {
  if (saveDir.empty()) return false;
  std::array<uint8_t, 0x9B> c = cfg_;
  auto put = [&](int o, int32_t v) { for (int k = 0; k < 4; ++k) c[size_t(o + k)] = uint8_t(uint32_t(v) >> (8 * k)); };
  for (int i = 0; i < 3; ++i) {
    put(0x21 + 4 * i, audio.on[i] ? 1 : 0);
    put(0x2D + 4 * i, audio.level[i]);
  }
  put(2, graphics.detail);
  put(6, graphics.ground);
  put(0xA, graphics.objects);
  put(0xE, graphics.lights);
  put(0x12, graphics.visual);
  put(0x16, graphics.explosions);
  put(0x1A, graphics.mapping);
  c[0x1E] = uint8_t(graphics.resolution);
  c[0x1F] = uint8_t(graphics.size);
  c[0x20] = uint8_t(audio.filter);
  put(0x3D, joyOpts.stick);
  put(0x41, joyOpts.rudder);
  put(0x45, joyOpts.throttle);
  put(0x49, joyOpts.ff);
  put(0x4D, joyOpts.di);
  for (size_t i = 0x65; i < 0x97; ++i) c[i] = 0;  // DAT_0060f2ed (50 bytes up to the next field +0x97)
  for (size_t i = 0; i < keySchemeName_.size() && i < 0x97 - 0x65 - 1; ++i) c[0x65 + i] = uint8_t(keySchemeName_[i]);
  std::ofstream f(saveDir / "sarac.cfh", std::ios::binary);
  f.write(reinterpret_cast<const char*>(c.data()), std::streamsize(c.size()));
  return bool(f);
}

bool FrontEnd::optionsClick(int x, int y) {
  if (state_ == State::CodeName && view_ && !view_->hidden.count(20) && comboClick(x, y)) return true;  // arena
  if (state_ == State::Options && optionsPage_ == 1 && view_) return periphClick(x, y);
  if (state_ == State::Options && optionsPage_ == 3 && view_) return graphicsClick(x, y);
  if (state_ == State::Options && optionsPage_ == 4 && view_) return keySetClick(x, y);
  if (state_ != State::Options || optionsPage_ != 2 || !view_) return false;
  if (comboClick(x, y)) return true;
  for (const Widget& w : view_->dlg.widgets) {
    const bool in = x >= w.x && x < w.x + std::max(w.w, 20) && y >= w.y && y < w.y + std::max(w.h, 20);
    if (!in) continue;
    for (int i = 0; i < 3; ++i) {
      const int box = 17 + 17 * i;
      if (w.tag == 'k' && w.id == box) {  // FUN_004ccd80 case 0x2b/0x2c: check box
        audio.on[i] = !audio.on[i];
        applyAudio();
        return true;
      }
      if (w.tag == 'a' && w.id > box && w.id <= box + 16 && audio.on[i]) {  // case 0x1a: bar button
        audio.level[i] = w.id - box;
        applyAudio();
        return true;
      }
    }
  }
  return false;
}

namespace {
constexpr int kKeyList = 1, kKeyCombo = 2;
bool sameText(const std::string& a, const std::string& b) {  // _strcmpi
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}
}  // namespace

std::filesystem::path FrontEnd::keySchemeFile(const std::string& name) const {
  // the original's file names are case-insensitive (Windows) - an existing file of another spelling is the
  // same scheme (case-sensitive file systems: Linux)
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(saveDir, ec)) {
    const std::filesystem::path& p = e.path();
    if (sameText(p.extension().string(), ".kbdv") && sameText(p.stem().string(), name)) return p;
  }
  return saveDir / (name + ".kbdv");  // "%s%s.kbdv" with the player directory DAT_0060e5e8
}

void FrontEnd::keySetRow(int row) {  // FUN_004641a0: "%s" of the name, then both bindings (FUN_0048fea0)
  if (!view_ || row < 0 || row >= int(keyRows_.size())) return;
  const KeyCommand& c = keymap.commands()[size_t(keyRows_[size_t(row)])];
  auto& lines = view_->linesOverride[kKeyList];
  if (int(lines.size()) <= row) lines.resize(size_t(row) + 1);
  lines[size_t(row)] = catalog_.text(c.text) + "\t" + keymap.keyName(c.bind[0]) + "\t" + keymap.keyName(c.bind[1]);
}

void FrontEnd::keySetRows() {
  for (int r = 0; r < int(keyRows_.size()); ++r) keySetRow(r);
}

void FrontEnd::keySetLoad() {  // FUN_00463dc0: Default = GAME.KBD + FUN_00471950, else "<dir><name>.kbdv"
  if (keyScheme_ == 0) return;
  if (keyScheme_ == 1) keymap.resetDefaults();
  else if (size_t(keyScheme_ - 1) < keySchemes_.size()) keymap.loadScheme(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]));
  keySetRows();
}

void FrontEnd::keySetCombo(bool init) {  // FUN_00463f90 (ECX = init)
  keySchemes_ = {keymap.defaultSchemeName()};
  if (init) keyScheme_ = sameText(keymap.defaultSchemeName(), keySchemeName_) ? 1 : 0;
  // _findfirst("<dir>*.kbdv"): files of version DAT_006351f8 = 1 (FUN_0048fb40), name without the extension.
  // **assumption** (A171): the directory order of the era's FAT file systems = creation order (oldest first; a
  // rewritten file keeps its slot) - taken from the birth time where the file system has one, else the write time
  auto created = [](const std::filesystem::path& p, std::error_code& ec) -> long long {
#if defined(_WIN32)
    struct _stat64 st{};  // NTFS / FAT: st_ctime is the creation time
    (void)ec;
    if (::_wstat64(p.c_str(), &st) != 0) return 0;
    return (long long)st.st_ctime * 1000000000LL;
#else
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0) return 0;
#ifdef __APPLE__
    (void)ec;
    return (long long)st.st_birthtimespec.tv_sec * 1000000000LL + st.st_birthtimespec.tv_nsec;
#else
    (void)ec;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
#endif
  };
  std::vector<std::pair<long long, std::string>> files;
  std::error_code ec;
  if (!saveDir.empty())
    for (const auto& e : std::filesystem::directory_iterator(saveDir, ec)) {
      const auto p = e.path();
      if (!e.is_regular_file() || !sameText(p.extension().string(), ".kbdv")) continue;
      if (Keymap::schemeVersion(p) != 1) continue;
      files.push_back({created(p, ec), p.stem().string()});
    }
  std::stable_sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& f : files) {
    keySchemes_.push_back(f.second);
    if (init && keyScheme_ == 0 && sameText(f.second, keySchemeName_)) keyScheme_ = int(keySchemes_.size());
  }
  if (init && keyScheme_ == 0) {
    keyScheme_ = 1;
    keySetLoad();
  }
  if (!view_) return;
  for (Widget& w : view_->dlg.widgets)
    if (w.id == kKeyCombo && w.tag == 'j') {
      w.texts.resize(2);
      w.texts.insert(w.texts.end(), keySchemes_.begin(), keySchemes_.end());
    }
}

void FrontEnd::keySetComboRefill() {  // FUN_00464130: refill, the selection at most the last line, reload it
  keySetCombo(false);
  if (int(keySchemes_.size()) < keyScheme_) --keyScheme_;
  keySetLoad();
}

void FrontEnd::keySetButtons() {  // FUN_00464500: 4 Lösche / 5 Widerrufe only for a scheme file (vtable +0x18)
  if (!view_) return;
  const bool on = keyScheme_ > 1;
  const uint16_t col = on ? uint16_t(0x17FB) : uint16_t((150 >> 3) << 11 | (150 >> 2) << 5 | (150 >> 3));
  for (int id : {4, 5}) {
    view_->textColor[id] = col;
    if (on) view_->disabled.erase(id);
    else view_->disabled.insert(id);
  }
}

void FrontEnd::keySetOpen() {  // FUN_00462fb0 event 0x0D
  if (!view_) return;
  view_->textOverride[10] = catalog_.text(88);  // DAT_006351e0[DAT_006351fc], title 0 of SetupKeyboard
  keyRows_.clear();
  view_->linesOverride[kKeyList].clear();
  for (size_t i = 0; i < keymap.commands().size(); ++i)
    if (keymap.commands()[i].context & 4) keyRows_.push_back(int(i));
  keySetRows();
  view_->lineScroll[kKeyList] = 0;
  view_->lineHighlight.erase(kKeyList);
  view_->cellCursor[kKeyList] = 0;
  view_->cellColumns[kKeyList] = {2, 3};  // FUN_00563dd0(2, 1) / (3, 1)
  view_->cellCursorColour = uint16_t((192 >> 3) << 11 | (192 >> 2) << 5 | (192 >> 3));  // +0x54 = Gfx_Rgb(0xC0..)
  keySetCombo(true);
  keySetButtons();
  keyCap_ = {};
  keyNewThenCapture_ = false;
  // event 0x11 (drawn under the widgets): darkening 20 around the scheme row (list x - 5, Neu y - 5, list width
  // + 10, Neu height + 10) and around headings + list (list x - 5, heading 40 y - 5, list width + 10, list height
  // + 0x23); a 1 px line (16, 252, 220) of list width + 11 at (list x - 5, list y - 5). List width includes the
  // scroller (in_ECX[5] += its width, FUN_005632d0)
  keySetBg_.assign(size_t(kScreenW) * kScreenH, 0);
  if (const Image* bg = ui_.image(view_->dlg.background); bg && bg->bpp == 2)
    for (int y = 0; y < std::min(kScreenH, bg->height); ++y)
      for (int x = 0; x < std::min(kScreenW, bg->width); ++x)
        keySetBg_[size_t(y) * kScreenW + x] = bg->pixels16[size_t(y) * bg->width + x];
  int lx = 0, ly = 0, lw = 0, lh = 0, nx = 0, ny = 0, nw = 0, nh = 0, hx = 0, hy = 0, hw = 0, hh = 0;
  debugWidgetRect(kKeyList, lx, ly, lw, lh);
  debugWidgetRect(3, nx, ny, nw, nh);
  debugWidgetRect(40, hx, hy, hw, hh);
  if (const auto sb = ui_.scrollBar(*view_, kKeyList)) lw += sb->width();
  const Font* f = ui_.font(13);
  const int rows = 17, sp = 3;  // fields 0 / 15 of list 1
  const int boxH = (f ? f->height : 13) * rows + (rows + 1) * sp;
  auto darken = [&](int x0, int y0, int w, int h, int amount) {
    for (int y = std::max(0, y0); y < std::min(kScreenH, y0 + h); ++y)
      for (int x = std::max(0, x0); x < std::min(kScreenW, x0 + w); ++x) {
        uint16_t& p = keySetBg_[size_t(y) * kScreenW + x];
        const int d = amount * 4;
        const int r = std::max(0, ((p >> 11) << 3) - d), g = std::max(0, (((p >> 5) & 63) << 2) - d),
                  b = std::max(0, ((p & 31) << 3) - d);
        p = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
      }
  };
  darken(lx - 5, ny - 5, lw + 10, nh + 10, 20);
  darken(lx - 5, hy - 5, lw + 10, boxH + 0x23, 20);
  for (int x = lx - 5; x < lx - 5 + lw + 11; ++x)
    if (x >= 0 && x < kScreenW && ly - 5 >= 0) keySetBg_[size_t(ly - 5) * kScreenW + x] = 0x17FB;
  view_->externalBackground = &keySetBg_;
}

void FrontEnd::keySetDoubleClick() {  // FUN_00462fb0 case 1, event 0x28
  const auto hl = view_->lineHighlight.find(kKeyList);
  const int col = view_->cellCursor[kKeyList];
  if (keyCap_.active || hl == view_->lineHighlight.end() || col <= 1) return;
  if (keyScheme_ == 1) {  // Default cannot be changed: first a new scheme (DAT_0063521c = 1, FUN_004644a0)
    keyNewThenCapture_ = true;
    subName_.clear();
    openSub("DLG\\OPTIONS\\KEY_SET\\NEW_KEY.DLG", 1);
    return;
  }
  // FUN_00462a00 overlay, old binding kept (DAT_00635210 / DAT_00635214), FUN_0048fe40 starts FUN_0048fb90
  const int cmd = keyRows_[size_t(hl->second)];
  keyCap_ = {true, cmd, col - 2, 0, keymap.commands()[size_t(cmd)].bind[size_t(col - 2)]};
}

void FrontEnd::captureKey(int dik, int mods) {  // FUN_0048fb90: key down
  (void)mods;
  if (!keyCap_.active) return;
  if (dik == 0x01) { keySetCaptured(true); return; }                     // Esc: cancelled
  if (dik == 0x1D || dik == 0x2A || dik == 0x36 || dik == 0x38) return;  // modifiers alone: still waiting
  if (dik > 0 && dik < 0x80) keyCap_.pending = dik;
}

void FrontEnd::captureKeyUp(int dik, int mods) {  // FUN_0048fb90 takes the key on its release
  if (!keyCap_.active || !keyCap_.pending || dik != keyCap_.pending) return;
  KeyCommand& c = keymap.commands()[size_t(keyCap_.cmd)];
  KeyBinding& b = c.bind[size_t(keyCap_.col)];
  // new modifier bits = held Ctrl/Shift/Alt | the one-press bit 8 of the old binding (of the other one when this
  // one was empty)
  const int once = (b.key == 0x7F ? c.bind[size_t(1 - keyCap_.col)].mod : b.mod) & 8;
  b = KeyBinding{(mods & 7) | once, dik};
  keySetCaptured(false);
}

void FrontEnd::keySetCaptured(bool cancelled) {  // FUN_00464290
  const int cmd = keyCap_.cmd, col = keyCap_.col;
  keyCap_.active = false;
  if (cancelled) {
    // a cancelled capture right after NEW_KEY replays the delete answer (DAT_00635220 = 2, event 0x2E): with the last
    // yes/no box answered "Ja" (DAT_006200b0 == 1) the new scheme is deleted again
    if (keyNewThenCapture_) {
      keyNewThenCapture_ = false;
      if (lastAnswer_ == 1 && keyScheme_ > 1) {
        std::error_code ec;
        std::filesystem::remove(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]), ec);
        keySetComboRefill();
        keySetButtons();
      }
    }
    return;
  }
  for (int r = 0; r < int(keyRows_.size()); ++r)
    if (keyRows_[size_t(r)] == cmd) { keySetRow(r); break; }
  keyNewThenCapture_ = false;
  const KeyBinding nb = keymap.commands()[size_t(cmd)].bind[size_t(col)];
  if (nb.key == 0x7F) return;
  // another command (context bit 0 set, bit 1 clear) with the same key and Ctrl/Shift/Alt bits -> BUG_KEY.DLG
  for (size_t i = 0; i < keymap.commands().size(); ++i) {
    const KeyCommand& o = keymap.commands()[i];
    if (int(i) == cmd || !(o.context & 1) || (o.context & 2)) continue;
    for (int k = 0; k < 2; ++k)
      if (o.bind[size_t(k)].key == nb.key && ((o.bind[size_t(k)].mod ^ nb.mod) & 7) == 0) {
        keyOther_ = int(i);
        keyOtherCol_ = k;
        keyCap_.cmd = cmd;
        keyCap_.col = col;
        subName_ = catalog_.text(o.text);
        openSub("DLG\\OPTIONS\\KEY_SET\\BUG_KEY.DLG", 3);
        if (sub_) sub_->view.textOverride[2] = subName_;  // FUN_00462be0 0x0D: STATIC_TEXT 2
        return;
      }
  }
}

void FrontEnd::keySetChoose(int line) {  // combo 2 event 0x26: save the scheme left, load the chosen one
  if (keyScheme_ > 1 && size_t(keyScheme_ - 1) < keySchemes_.size())
    keymap.save(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]));
  keyScheme_ = line + 1;
  keySetLoad();
  keySetButtons();
}

void FrontEnd::keySetButton(int id) {
  if (view_ && view_->disabled.count(id)) return;
  switch (id) {
    case 3:  // Neu
      subName_.clear();
      openSub("DLG\\OPTIONS\\KEY_SET\\NEW_KEY.DLG", 1);
      break;
    case 4:  // Lösche: question 85 (FUN_004351c0 font 13, darkening 50, pads 0x2D / 0x23, (200, 0, 0), no frame)
      if (keyScheme_ > 1)
        showQuestion(catalog_.text(85), [this](bool yes) {
          if (!yes) { keyNewThenCapture_ = false; return; }
          std::error_code ec;
          std::filesystem::remove(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]), ec);
          keySetComboRefill();
          keySetButtons();
        }, QuestionStyle{13, 50, 100, 0x2D, 0x23, uint16_t(200 >> 3 << 11), false});
      break;
    case 5:  // Widerrufe Änderungen
      keySetLoad();
      keyNewThenCapture_ = false;
      break;
    case 6:  // Ok: the selected scheme becomes the setting (DAT_00635200), a file scheme is saved
      if (keyScheme_ > 0) {
        keySchemeName_ = keySchemes_[size_t(keyScheme_ - 1)];
        if (keyScheme_ > 1) keymap.save(keySchemeFile(keySchemeName_));
      }
      // FUN_00462fb0 case 6: the name goes to DAT_0060f2ed (sarac.cfh +0x65) in memory only; PERIPH Ok (0x3C) writes
      // it (FUN_004274b0), PERIPH Abbrechen (0x3D) reads the file again (FUN_00427390(1)) - the table stays loaded
      optionsPage_ = 1;
      enter(State::Options);
      break;
    case 7:  // Abbrechen: the selected scheme again
      keySetLoad();
      optionsPage_ = 1;
      enter(State::Options);
      break;
    default: break;
  }
}

void FrontEnd::keySetNewName() {  // FUN_00462fb0 event 0x2E, DAT_00635220 = 1
  std::string name = subName_;
  // FUN_0045f480: spaces around removed; empty or with one of / * ? " < > | -> refused
  const size_t a = name.find_first_not_of(' '), e = name.find_last_not_of(' ');
  name = a == std::string::npos ? std::string() : name.substr(a, e - a + 1);
  if (name.empty() || name.find_first_of("/*?\"<>|") != std::string::npos) { keyNewThenCapture_ = false; return; }
  // an extension other than ".kbdv" is cut off
  if (const size_t dot = name.rfind('.'); dot != std::string::npos && !sameText(name.substr(dot), ".kbdv"))
    name.erase(dot);
  if (name.empty()) { keyNewThenCapture_ = false; return; }
  subName_ = name;
  for (size_t i = 0; i < keySchemes_.size(); ++i)
    if (sameText(keySchemes_[i], name)) {
      if (i == 0) {  // "Default": select it (DAT_0063521c stays)
        keyScheme_ = 1;
        keySetLoad();
        keySetButtons();
        return;
      }
      openSub("DLG\\OPTIONS\\KEY_SET\\SCH_EXI.DLG", 4);
      return;
    }
  keymap.save(keySchemeFile(name));
  keyScheme_ = int(keySchemes_.size()) + 1;  // the new last line
  keySetComboRefill();
  keySetButtons();
  if (keyNewThenCapture_) keySetDoubleClick();  // the double click again (ECX 0x28), now on the file scheme
}

void FrontEnd::keySetOverwrite() {  // DAT_00635220 = 4, Ok (1) of SCH_EXI
  std::string name = subName_;
  if (const size_t dot = name.rfind('.'); dot != std::string::npos && !sameText(name.substr(dot), ".kbdv"))
    name.erase(dot);
  for (size_t i = 0; i < keySchemes_.size(); ++i)
    if (sameText(keySchemes_[i], name)) { keyScheme_ = int(i) + 1; break; }
  keymap.save(keySchemeFile(name));
  keySetComboRefill();
  keySetButtons();
  if (keyNewThenCapture_) keySetDoubleClick();
}

bool FrontEnd::keySetClick(int x, int y) {
  if (!okBox_.empty()) return false;
  if (keyCap_.active) { keySetCaptured(true); return true; }  // FUN_0048fb90: a mouse click cancels
  if (comboClick(x, y)) return true;
  if (comboOpen_) return true;
  return ui_.listClick(*view_, kKeyList, x, y);  // event 1 -> row / column cursor (0x26: nothing to do)
}

bool FrontEnd::keySetKey(int k) {  // LIST_BOX keys (SDL keycodes -> DIK), others as event 0x16 to the dialog
  int dik = 0;
  switch (k) {
    case 0x40000052: dik = 0x48; break;  // up
    case 0x40000051: dik = 0x50; break;  // down
    case 0x4000004B: dik = 0x49; break;  // page up
    case 0x4000004E: dik = 0x51; break;  // page down
    case 0x40000050: dik = 0x4B; break;  // left
    case 0x4000004F: dik = 0x4D; break;  // right
    case 0x7F: dik = 0x53; break;        // Entf
    default: return false;
  }
  if (ui_.listKey(*view_, kKeyList, dik)) return true;
  if (dik == 0x53) {  // event 0x16 -0x53: clear the binding under the column cursor of a file scheme
    const auto hl = view_->lineHighlight.find(kKeyList);
    const int col = view_->cellCursor[kKeyList];
    if (keyScheme_ > 1 && hl != view_->lineHighlight.end() && col > 1) {
      KeyBinding& b = keymap.commands()[size_t(keyRows_[size_t(hl->second)])].bind[size_t(col - 2)];
      b.key = 0x7F;
      b.mod &= 0xF8;
      keySetRow(hl->second);
    }
    return true;
  }
  return false;
}

void FrontEnd::drawKeySet(Framebuffer& fb) {  // FUN_00462a00: centred black box with texts 86 / 87 in white
  if (!keyCap_.active) return;
  const Font* f = ui_.fontId(21);
  if (!f) return;
  const std::string t1 = catalog_.text(86), t2 = catalog_.text(87);
  const int w = std::max(f->textWidth(t1), f->textWidth(t2)) + 30, h = 2 * f->height + 30;
  const int x = (kScreenW - w) / 2, y = (kScreenH - h) / 2;
  for (int iy = std::max(0, y); iy < std::min(kScreenH, y + h); ++iy)
    for (int ix = std::max(0, x); ix < std::min(kScreenW, x + w); ++ix) fb.set(ix, iy, 0);
  ui_.drawText(fb, *f, x + (w - f->textWidth(t1)) / 2, y + 10, t1, 0xFFFF);
  ui_.drawText(fb, *f, x + (w - f->textWidth(t2)) / 2, y + f->height + 20, t2, 0xFFFF);
}

void FrontEnd::openSub(const char* dlg, int kind) {  // FUN_00431040: centred (x/y -1), darkening 'o', focus '`'
  auto d = loadDialog(vfs_, dlg);
  if (!d) return;
  sub_ = std::make_unique<SubDialog>();
  sub_->kind = kind;
  DialogView& v = sub_->view;
  v.dlg = std::move(*d);
  if (v.dlg.x < 0) v.dlg.x = (kScreenW - v.dlg.w) / 2;
  if (v.dlg.y < 0) v.dlg.y = (kScreenH - v.dlg.h) / 2;
  for (size_t i = 0; i < v.dlg.widgets.size(); ++i)
    if (v.dlg.widgets[i].tag == '`') {  // default focus: the element after the mark
      for (size_t j = i + 1; j < v.dlg.widgets.size(); ++j)
        if (v.dlg.widgets[j].tag == 'h') { v.focusInput = v.dlg.widgets[j].id; break; }
      if (v.focusInput < 0)
        for (size_t j = i; j-- > 0;)
          if (v.dlg.widgets[j].tag == 'h') { v.focusInput = v.dlg.widgets[j].id; break; }
    }
  if (kind == 1) v.textOverride[1] = sub_->input;
}

void FrontEnd::pushSub(const char* dlg, int kind) {  // FUN_00435070: over the open dialog (A237)
  std::unique_ptr<SubDialog> below = std::move(sub_);
  openSub(dlg, kind);
  if (sub_ && !okBox_.empty()) sub_->overOk = true;  // FUN_00435070 over the OK box (A237)
  if (below) {
    if (sub_) subBelow_.push_back(std::move(below));
    else sub_ = std::move(below);  // the dialog could not be loaded: the old one stays on top
  }
}

void FrontEnd::subRestore() {  // the top dialog ended: the one beneath is the top again
  if (!sub_ && !subBelow_.empty()) {
    sub_ = std::move(subBelow_.back());
    subBelow_.pop_back();
  }
}

FrontEnd::SubDialog* FrontEnd::findSub(int kind) {
  if (sub_ && sub_->kind == kind) return sub_.get();
  for (auto& s : subBelow_)
    if (s->kind == kind) return s.get();
  return nullptr;
}

void FrontEnd::dropSub(int kind) {
  if (sub_ && sub_->kind == kind) {
    sub_.reset();
    subRestore();
    return;
  }
  for (auto it = subBelow_.begin(); it != subBelow_.end(); ++it)
    if ((*it)->kind == kind) { subBelow_.erase(it); return; }
}

void FrontEnd::closeSub(int result) {  // the dialog ends, the editor gets event 0x2E with DAT_0062009c = result
  const int kind = sub_ ? sub_->kind : 0;
  if (kind == 1 && result > 0) subName_ = sub_->input;
  sub_.reset();
  switch (kind) {
    case 1: keySetNewName(); break;
    case 3: {  // BUG_KEY: Abbrechen (4) restores the binding, else (Ok, Esc) the other command loses its key
      if (result == 4) {
        keymap.commands()[size_t(keyCap_.cmd)].bind[size_t(keyCap_.col)] = keyCap_.old;
        if (const auto hl = view_->lineHighlight.find(kKeyList); hl != view_->lineHighlight.end()) keySetRow(hl->second);
      } else if (keyOther_ >= 0) {
        KeyBinding& b = keymap.commands()[size_t(keyOther_)].bind[size_t(keyOtherCol_)];
        b.key = 0x7F;
        b.mod &= 0xF8;
        keySetRow(keyOther_);  // FUN_004641a0 with ECX = command + 1 used as row number (0x463897)
      }
      keyOther_ = -1;
      break;
    }
    case 4:
      if (result == 1) keySetOverwrite();
      else keyNewThenCapture_ = false;
      break;
    case kSubRadioMenu: radioMenuChoice(result); break;
    default: break;
  }
  subRestore();
}

void FrontEnd::subButton(int id) {
  if (!sub_) return;
  switch (sub_->kind) {
    case 1:  // FUN_00462d60: Ok (3) with a name -> 2, empty -> stays; Abbrechen (4) -> nothing
      if (id == 3) { if (!sub_->input.empty()) closeSub(2); }
      else if (id == 4) { sub_->input.clear(); closeSub(0); }
      break;
    case 3: if (id == 3 || id == 4) closeSub(id); break;  // FUN_00462be0: result = button id
    case 4: if (id == 1 || id == 2) closeSub(id); break;  // FUN_00462f20
    case kSubReport:  // FUN_004e5980 0x1D: OK (2) / Abbrechen (3)
      if (id == 2) reportOk();
      else if (id == 3) endSub();
      break;
    case kSubReportDone: if (id == 2) endSub(); break;  // FUN_004e5240 0x1D
    case kSubLogDone: if (id == 2) endSub(); break;     // FUN_004e6030 0x1D: KEYDIAL, the dialog ends
    default: break;
  }
}

void FrontEnd::openOptionsAtSea() {  // FUN_00479fe0
  saveOptions();  // FUN_004274b0 Cfg_Save (FUN_00427660 before: the current settings into DAT_0060f288)
  optionsAtSea_ = true;
  optionsPage_ = 0;
  enter(State::Options);
}

std::string FrontEnd::helpTopic() const {  // FUN_0047a500, top dialog FUN_00430ef0, its id +0x20
  const int id = sub_ ? sub_->view.dlg.id : licence_ ? licence_->dlg.id : view_ ? view_->dlg.id : -1;
  switch (id) {
    case 10: {  // city: name of the docked city (+0x3CC <= 4: city +0x140, a copy of +0x120), else "PIRATE%i"
      if (currentCity < 0) return "";
      if (currentCity > 4) return "PIRATE" + std::to_string(currentCity - 4);
      std::string n = cityName(currentCity);
      for (char& c : n) c = char(std::toupper(uint8_t(c)));
      return n;
    }
    case 0x28: return "DRYDOCK";
    case 0x29: return "CSHIP";
    case 0x2A: return "SUPLSHOP";
    case 0x30: return "PURCUPGR";
    case 0x32: return "CARGOBAY";
    case 0x33: return "MONEY";
    case 0x36: return "PLPLDOCK";
    case 0x46: return "AUTOPIL";
    case 0x47: return "DORMANT";
    case 0x48: return "CAMERA";
    case 0x4A: return "TELEPORT";
    case 100: return "MANPLANT";
    case 0x65: case 0x66: return "REFOWNBR";
    case 0x67: return "REFOWNMS";
    case 0x68: return "REFOWNWH";
    case 0x69: return "REFCUSTS";
    case 0x6A: return "REFOWN";
    default: return "";  // 0x14 radio (MRADIO* / PCLUB*) and 0x96..0x9A lobby: network
  }
}

bool FrontEnd::openHelp(const std::string& topic, const std::vector<uint16_t>& screen) {
  if (topic.empty() || helpOpen()) return false;
  const std::string dlg = "DLG\\HELP\\" + topic + ".DLG";
  auto d = loadDialog(vfs_, dlg);
  if (!d) return false;
  // FUN_0047ad10: the screen at half size (FUN_00576e8a, every second pixel and row) as DLG\HELP\IMAGES\<topic>
  if (screen.size() == size_t(kScreenW) * kScreenH) {
    Image img;
    img.width = kScreenW / 2;
    img.height = kScreenH / 2;
    img.pixels16.resize(size_t(img.width) * img.height);
    for (int y = 0; y < img.height; ++y)
      for (int x = 0; x < img.width; ++x)
        img.pixels16[size_t(y) * img.width + x] = screen[size_t(y * 2) * kScreenW + x * 2];
    img.updateKeyed();
    ui_.setImage("DLG\\HELP\\IMAGES\\" + topic, std::move(img));
  }
  openSub(dlg.c_str(), kSubHelp);
  return helpOpen();
}

void FrontEnd::drawSub(Framebuffer& fb) {
  subRestore();
  if (!sub_) return;
  // the stack from the bottom; with the OK box open the dialogs pushed over it follow it
  const bool split = !okBox_.empty();
  for (const auto& s : subBelow_)
    if (!split || !s->overOk) drawSubDialog(fb, *s, false);
  if (!split || !sub_->overOk) drawSubDialog(fb, *sub_, true);
}

void FrontEnd::drawSubOverOk(Framebuffer& fb) {
  if (okBox_.empty() || !sub_) return;
  for (const auto& s : subBelow_)
    if (s->overOk) drawSubDialog(fb, *s, false);
  if (sub_->overOk) drawSubDialog(fb, *sub_, true);
}

void FrontEnd::drawSubDialog(Framebuffer& fb, const SubDialog& s, bool top) {
  const DialogView& v = s.view;
  int dark = 0;
  for (const Widget& w : v.dlg.widgets)
    if (w.tag == 'o' && !w.fields.empty()) dark = w.fields[0] * 4;
  for (int y = std::max(0, v.dlg.y); y < std::min(kScreenH, v.dlg.y + v.dlg.h); ++y)
    for (int x = std::max(0, v.dlg.x); x < std::min(kScreenW, v.dlg.x + v.dlg.w); ++x) {
      uint16_t& p = fb.px[size_t(y) * kScreenW + x];
      const int r = std::max(0, ((p >> 11) << 3) - dark), g = std::max(0, (((p >> 5) & 63) << 2) - dark),
                b = std::max(0, ((p & 31) << 3) - dark);
      p = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    }
  drawSubFrame(fb, s);
  ui_.drawDialog(fb, v, top ? mx_ : -1, top ? my_ : -1, now_);
}

// FUN_00479730 (before FUN_004796e0 / FUN_004797e0 open their dialog): area = widget 996 of the open dialog, else the
// dialog's own rectangle; 1 x 1 keeps the previous values (CHAT_PRV / CHAT_EPC carry such a 996); no dialog: all 0
void FrontEnd::chatAreaUpdate() {
  // the top of the dialog stack (FUN_00430ef0): an open sub dialog, else the screen (dialogs stack)
  if (!sub_ && !view_) { chatArea_[0] = chatArea_[1] = chatArea_[2] = chatArea_[3] = 0; return; }
  const DialogView& v = sub_ ? sub_->view : *view_;
  int a[4] = {v.dlg.x, v.dlg.y, v.dlg.w, v.dlg.h};
  for (const Widget& w : v.dlg.widgets)
    if (w.id == 996) { a[0] = v.dlg.x + w.x; a[1] = v.dlg.y + w.y; a[2] = w.w; a[3] = w.h; break; }
  if (a[2] == 1 && a[3] == 1) return;
  for (int i = 0; i < 4; ++i) chatArea_[i] = a[i];
}

// size of a widget as the original object has it: text buttons ('b'/'c', DLG size 0) take their picture's
bool FrontEnd::widgetSize(const DialogView& v, int id, int& w, int& h) {
  for (const Widget& x : v.dlg.widgets) {
    if (x.id != id) continue;
    w = x.w;
    h = x.h;
    if ((x.tag == 'b' || x.tag == 'c') && !x.texts.empty()) {
      const Image* img = ui_.image(x.texts[0] + "1D");
      if (!img) img = ui_.image(x.texts[0]);
      if (img) { w = img->width; h = img->height; }
    }
    return true;
  }
  return false;
}

// FUN_00560c20: ((width - text width) / width of " ") / 2 spaces in front of the text, in the widget's font
std::string FrontEnd::centredBySpaces(const DialogView& v, int id, const std::string& text) {
  for (const Widget& x : v.dlg.widgets) {
    if (x.id != id) continue;
    const Font* f = ui_.fontId(x.fontHeight ? x.fontHeight : 21);
    if (!f) return text;
    const int sw = f->textWidth(" ");
    if (sw <= 0) return text;
    const int n = ((x.w - f->textWidth(text)) / sw) / 2;
    return n > 0 ? std::string(size_t(n), ' ') + text : text;
  }
  return text;
}

void FrontEnd::placeChatBlock(DialogView& v, int right, int bottom, const std::vector<int>& moved,
                              const std::vector<int>& centred) {
  int rw = 0, rh = 0, bw = 0, bh = 0;
  int rx = 0, by = 0;
  for (const Widget& x : v.dlg.widgets) {
    if (x.id == right) rx = x.x;
    if (x.id == bottom) by = x.y;
  }
  widgetSize(v, right, rw, rh);
  widgetSize(v, bottom, bw, bh);
  const int w = rx + rw, h = by + bh;
  int ox, oy;
  if (chatArea_[2] < w || chatArea_[3] < h) {  // asm 0x4e4ca9: does not fit -> centred on the screen
    ox = (kScreenW - w) / 2;
    oy = (kScreenH - h) / 2;
  } else {
    ox = (chatArea_[2] - w) / 2 + chatArea_[0];
    oy = (chatArea_[3] - h) / 2 + chatArea_[1];
  }
  for (int id : centred) {
    std::string t;
    for (const Widget& x : v.dlg.widgets)
      if (x.id == id && !x.texts.empty()) t = x.texts[0];
    if (auto it = v.textOverride.find(id); it != v.textOverride.end()) t = it->second;
    v.textOverride[id] = centredBySpaces(v, id, t);
  }
  for (Widget& x : v.dlg.widgets)
    if (std::find(moved.begin(), moved.end(), x.id) != moved.end()) { x.x += ox; x.y += oy; }
}

// event 0x11 (asm 0x4e4e82..0x4e4fa0): FUN_00483700 fills (x - 10, y - 10) (W + 20) x (H + 20) in (4,4,4), then four
// 1-pixel lines in (8,172,16) round (x - 5, y - 5) .. (x + W + 5, y + H + 5); x = widget frameX, y = widget frameY,
// W = width of frameX, H = bottom of frameBottom - y
void FrontEnd::drawSubFrame(Framebuffer& fb, const SubDialog& s) {
  if (!s.frameX) return;
  const DialogView& v = s.view;
  int x = 0, y = 0, by = 0, W = 0, h0 = 0, bw = 0, bh = 0;
  for (const Widget& w : v.dlg.widgets) {
    if (w.id == s.frameX) x = v.dlg.x + w.x;
    if (w.id == s.frameY) y = v.dlg.y + w.y;
    if (w.id == s.frameBottom) by = v.dlg.y + w.y;
  }
  widgetSize(v, s.frameX, W, h0);
  widgetSize(v, s.frameBottom, bw, bh);
  const int H = by + bh - y;
  auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  auto fill = [&](int x0, int y0, int w, int h, uint16_t c) {
    for (int yy = std::max(0, y0); yy < std::min(kScreenH, y0 + h); ++yy)
      for (int xx = std::max(0, x0); xx < std::min(kScreenW, x0 + w); ++xx) fb.px[size_t(yy) * kScreenW + xx] = c;
  };
  fill(x - 10, y - 10, W + 20, H + 20, rgb(4, 4, 4));
  const uint16_t g = rgb(8, 172, 16);
  fill(x - 5, y - 5, W + 11, 1, g);
  fill(x - 5, y + H + 5, W + 11, 1, g);
  fill(x - 5, y - 5, 1, H + 11, g);
  fill(x + W + 5, y - 5, 1, H + 11, g);
}

bool FrontEnd::subClick(int x, int y) {
  if (!sub_) return false;
  if (sub_->kind == kSubHelp) {  // FUN_004cc140: event 0x1D (a button) / 4 / 0x31 -> 0, the dialog ends
    if (scrollPress(x, y)) { scrollRelease(x, y); return true; }
    const int id = ui_.hitTest(sub_->view, x, y);
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == id && id > 0 && (w.tag == 'd' || w.tag == 'g' || w.tag == 'b' || w.tag == 'c')) { closeSub(0); break; }
    return true;
  }
  if (sub_->kind == kSubPrivWait || sub_->kind == kSubPrivInvite) {
    const int id = ui_.hitTest(sub_->view, x, y);
    PrivateChat* p = radioLink_.priv;
    if (sub_->kind == kSubPrivWait && id == 3 && !sub_->view.hidden.count(3)) {  // 0x1D: the dialog ends
      endSub();
      if (p) p->closeWait();
    } else if (sub_->kind == kSubPrivInvite && (id == 2 || id == 3)) {  // 0x1D -> DAT_0062009c; 0x15: 2 -> FUN_0041e910
      endSub();
      if (p) p->answer(id == 2);
    }
    return true;
  }
  if (sub_->kind == kSubPrivLeft) {  // FUN_004e41c0 0x1D: KEYDIAL, the dialog ends (only OK 3 is a button)
    if (ui_.hitTest(sub_->view, x, y) == 3) endSub();
    return true;
  }
  if (sub_->kind == kSubReport) {
    const int id = ui_.hitTest(sub_->view, x, y);
    if (id == 2 || id == 3) subButton(id);  // Abbrechen: DAT_0062009c = 3, nothing sent
    else reportRowClick(ui_.textBoxLineAt(sub_->view, 1, x, y));
    return true;
  }
  if (sub_->kind == kSubReportDone || sub_->kind == kSubLogDone) {  // FUN_004e5240 / FUN_004e6030 0x1D: OK (2)
    if (ui_.hitTest(sub_->view, x, y) == 2) endSub();
    return true;
  }
  if (sub_->kind == kSubRadioMenu) {  // FUN_004e3c80 (jump table 0x4e40a0 / 0x4e40c0): a click (LIST_BOX 0x26) only
    // marks the row (default case, the menu stays); beside the rows nothing happens. The choice: double click 0x28
    // (doubleClick) or Return 0x16
    ui_.listClick(sub_->view, 1, x, y);
    return true;
  }
  const int id = ui_.hitTest(sub_->view, x, y);
  if (id > 0)
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == id && w.tag == 'd') { subButton(id); break; }
  return true;  // modal
}

int FrontEnd::comboLine(int id) const {
  if (state_ == State::CodeName && id == 20) return std::clamp(arena, 1, 10) - 1;
  if (optionsPage_ == 2 && id == 16) return audio.filter;
  if (optionsPage_ == 4 && id == 2) return keyScheme_ - 1;
  if (optionsPage_ == 3) {  // FUN_004ce070: FUN_00567650((detail != 0) + 1) / (resolution)
    if (id == 2) return graphics.detail != 0;
    if (id == 20) {
      if (!graphics.screen.empty())  // A316: lines after the three stages
        for (size_t i = 0; i < screenChoices.size(); ++i)
          if (screenChoices[i].value == graphics.screen) return 3 + int(i);
      return graphics.resolution - 1;
    }
  }
  return 0;
}

void FrontEnd::comboChoose(int id, int line) {
  if (state_ == State::CodeName) {  // FUN_004c5cd0 event 0x15: DAT_005ddce0 = cursor (1-based)
    if (id == 20) arena = line + 1;
    return;
  }
  if (optionsPage_ == 4 && id == 2) { keySetChoose(line); return; }
  if (optionsPage_ == 2 && id == 16) {  // FUN_004ccd80 case 0x26: DAT_0060f2a8 = cursor - 1
    audio.filter = line;
    applyAudio();
  }
  if (optionsPage_ == 3) {
    if (id == 2) setDetail(line != 0);       // case 0x26: detail = (cursor != 1), preset
    if (id == 20 && line < 3) {  // case 0x26: DAT_0060f2a6 = cursor
      graphics.resolution = line + 1;
      graphics.screen.clear();
    } else if (id == 20 && size_t(line - 3) < screenChoices.size()) {  // A316: another size, drawn at full stage
      graphics.resolution = 1;
      graphics.screen = screenChoices[size_t(line - 3)].value;
    }
  }
}

namespace {
// geometry of a combo box from its dialog fields (FUN_005671c0): label w h = fields 1 / 2; the arrow button right of
// the label and the list below it, both 1 px further when the label frame colour (+0x14E..+0x150, label bytes 7..9)
// is not black (FUN_00560a90); list rows = font height + 2 (FUN_00564d50), list width = label width
struct ComboGeo { int lw, lh, gap, sp; };
ComboGeo comboGeo(const Widget& w) {
  auto fld = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
  ComboGeo g{fld(1) > 0 ? fld(1) : 100, fld(2) > 0 ? fld(2) : 20, 0, fld(39)};
  g.gap = (fld(10) | fld(11) | fld(12)) != 0 ? 1 : 0;
  return g;
}
}  // namespace

DialogView FrontEnd::comboListView(const Widget& w) const {
  // the list (-3) is a LIST_BOX of the box fields (from field 24, FUN_005632d0) below the label, with its scroller
  DialogView v;
  Widget b;
  const ComboGeo g = comboGeo(w);
  b.tag = 'i';
  b.id = w.id;
  b.x = w.x;
  b.y = w.y + g.lh + g.gap;
  b.w = g.lw;
  if (w.fields.size() > 24) b.fields.assign(w.fields.begin() + 24, w.fields.end());
  auto fld = [&](size_t i) { return i < b.fields.size() ? b.fields[i] : 0; };
  b.fontHeight = fld(2) ? fld(2) : 13;
  b.color = {uint8_t(fld(3)), uint8_t(fld(4)), uint8_t(fld(5))};
  b.scrollFields = w.scrollFields;
  b.scrollImages = w.scrollImages;
  v.dlg.widgets.push_back(b);
  if (w.texts.size() > 2) v.linesOverride[w.id].assign(w.texts.begin() + 2, w.texts.end());
  else v.linesOverride[w.id] = {};
  v.lineScroll[w.id] = comboFirst_;
  v.lineHighlight[w.id] = comboCursor_;
  return v;
}

int FrontEnd::comboRows(const Widget& w) { return w.fields.size() > 24 ? std::max(1, w.fields[24]) : 1; }

void FrontEnd::comboShowCursor(const Widget& w) {  // keep the cursor row in the window (FUN_00564cb0)
  const int rows = comboRows(w);
  if (comboCursor_ < comboFirst_) comboFirst_ = comboCursor_;
  if (comboCursor_ >= comboFirst_ + rows) comboFirst_ = comboCursor_ - rows + 1;
  comboFirst_ = std::max(0, comboFirst_);
}

void FrontEnd::comboOpenList(int id) {  // FUN_00567850 event 0x1D on the arrow (-2), list with >= 2 lines
  if (!view_) return;
  comboOpen_ = id;
  comboCursor_ = comboLine(id);
  comboFirst_ = 0;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == id && w.tag == 'j') comboShowCursor(w);
  comboHidden_ = view_->hidden;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id != id) view_->hidden.insert(w.id);
}

void FrontEnd::comboCloseList() {  // FUN_00567760
  if (view_ && comboOpen_) view_->hidden = comboHidden_;
  comboOpen_ = 0;
  comboDrag_ = false;
}

bool FrontEnd::comboClick(int x, int y) {
  if (!view_) return false;
  const Font* f = ui_.font(13);
  for (const Widget& w : view_->dlg.widgets) {
    if (w.tag != 'j' || view_->hidden.count(w.id)) continue;
    const ComboGeo g = comboGeo(w);
    const Image* a = w.texts.size() > 1 ? ui_.image(w.texts[1] + "1D") : nullptr;
    const int ax = w.x + g.lw + g.gap, aw = a ? a->width : 20, ah = a ? a->height : g.lh;
    const bool onArrow = x >= ax && x < ax + aw && y >= w.y && y < w.y + ah;
    const bool onLabel = x >= w.x && x < w.x + g.lw && y >= w.y && y < w.y + g.lh;
    const int lines = int(w.texts.size()) - 2;
    if (comboOpen_ == w.id) {
      DialogView lv = comboListView(w);
      if (const auto sb = ui_.scrollBar(lv, w.id)) {  // the list's scroller (FUN_0055f990)
        const auto part = sb->partAt(x, y);
        // arrows step at once; the track pages only on timer ticks (period +0x30 = 0 here: never); the slider is
        // held (0x1A: +0x78 = 1, old value +0x60) and follows the mouse (event 7) until the release
        if (part == Ui::ScrollBar::Up) comboFirst_ = std::max(0, sb->val - sb->step - 1);
        else if (part == Ui::ScrollBar::Down) comboFirst_ = std::min(sb->hi, sb->val + sb->step) - 1;
        else if (part == Ui::ScrollBar::Thumb) { comboDrag_ = true; comboDragOld_ = comboFirst_; }
        if (part != Ui::ScrollBar::None) return true;
      }
      if (const int l = ui_.textBoxLineAt(lv, w.id, x, y); l >= 0) {  // list (-3): event 0x26 with the cursor
        comboCursor_ = l;
        const int id = w.id, line = comboCursor_;
        comboCloseList();
        comboChoose(id, line);
        return true;
      }
      if (onArrow || onLabel) { comboCloseList(); return true; }  // 0x1D on the arrow / 1 on the label: close
      return true;  // everything else is hidden
    }
    if (onArrow && lines >= 2 && !comboOpen_) { comboOpenList(w.id); return true; }
  }
  return comboOpen_ != 0;
}

std::optional<Ui::ScrollBar> FrontEnd::comboScrollBar() {
  if (!view_ || !comboOpen_) return std::nullopt;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_ && w.tag == 'j') return ui_.scrollBar(comboListView(w), w.id);
  return std::nullopt;
}

void FrontEnd::comboDragMove(int y) {  // FUN_0055f990 event 7 with +0x78: value at the mouse (FUN_00560380/410)
  if (const auto sb = comboScrollBar()) comboFirst_ = std::clamp(sb->valueAt(y), sb->lo, sb->hi) - 1;
}

void FrontEnd::comboDragRelease(int x, int y) {
  // FUN_0055f990: over the slider 0x1B takes the mouse position; afterwards the release broadcast (2, 0) ends a drag
  // still on: over the arrows minimum / maximum, anywhere else the value from before the drag (+0x60) - as scroller
  comboDrag_ = false;
  const auto sb = comboScrollBar();
  if (!sb) return;
  switch (sb->partAt(x, y)) {
    case Ui::ScrollBar::Thumb: comboFirst_ = std::clamp(sb->valueAt(y), sb->lo, sb->hi) - 1; break;
    case Ui::ScrollBar::Up: comboFirst_ = sb->lo - 1; break;
    case Ui::ScrollBar::Down: comboFirst_ = sb->hi - 1; break;
    default: comboFirst_ = comboDragOld_; break;
  }
}

bool FrontEnd::comboKey(int k) {
  if (!comboOpen_ || !view_) return false;
  int lines = 0;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_) lines = int(w.texts.size()) - 2;
  if (k == 0x40000052 || k == 0x40000050) comboCursor_ = std::max(0, comboCursor_ - 1);  // FUN_00566cd0
  else if (k == 0x40000051 || k == 0x4000004F) comboCursor_ = std::min(lines - 1, comboCursor_ + 1);  // FUN_00566dc0
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_ && w.tag == 'j') comboShowCursor(w);
  if (k == kKeyReturn) {  // 0x0D -> event 0x26 with the cursor
    const int id = comboOpen_, line = comboCursor_;
    comboCloseList();
    comboChoose(id, line);
  } else if (k == kKeyEscape) {
    // FUN_00567850 0x56787f: FUN_0055bd50 with ECX = 0 = keyboard focus to nobody (FUN_0055bd10); the combo box gets
    // event 0x19 (focus lost) and closes the open list (FUN_00567760) - nothing else (A140, confirmed)
    comboCloseList();
  }
  return true;
}

// ---- joystick: PERIPH.DLG (FUN_004cf520) and the calibration screens (docs/gameplay/17_input.md) ----
void FrontEnd::loadJoyCalib() {
  if (!saveDir.empty()) joy::loadCalib(saveDir / "periph.cfh", joyCalib);
}

bool FrontEnd::saveJoyCalib() const {
  return !saveDir.empty() && joy::saveCalib(saveDir / "periph.cfh", joyCalib);
}

void FrontEnd::applyJoyCaps() {  // FUN_004cf520 0x15 (also after 0x3C Ok / 0x3D Abbrechen)
  if (!joyCaps.present) joyOpts.stick = false;
  if (!joyCaps.rudder) joyOpts.rudder = false;
  if (!joyCaps.throttle) joyOpts.throttle = false;
  if (!joyCaps.ff) joyOpts.ff = false;
}

void FrontEnd::periphCheck(int id, bool on) { if (view_) view_->checks[id] = on; }

void FrontEnd::periphSetButton(int id, bool on) {  // vtable +0x18(on), +0x4C..+0x4E
  if (!view_) return;
  view_->textColor[id] = on ? uint16_t(0x17FB) : rgb565(150, 150, 150);
  if (on) view_->disabled.erase(id);
  else view_->disabled.insert(id);
}

void FrontEnd::periphOpen() {  // FUN_004cf520 0x0D
  if (!view_) return;
  joyBackup_ = joyOpts;
  const uint16_t grey = rgb565(150, 150, 150);
  periphCheck(20, joyOpts.stick);
  periphCheck(30, joyOpts.rudder);
  periphCheck(40, joyOpts.throttle);
  periphCheck(70, joyOpts.ff);
  if (!joyCaps.ff) {  // label 71 (150,150,170), check box 70 (150,150,150) and off
    view_->textColor[71] = rgb565(150, 150, 170);
    view_->textColor[70] = grey;
    view_->disabled.insert(70);
  }
  if (!joyOpts.stick) view_->disabled.insert(70);
  periphSetButton(21, joyOpts.stick);
  periphSetButton(31, joyOpts.rudder);
  periphSetButton(41, joyOpts.throttle);
  if (!joyCaps.present) {  // DAT_0063a358 == 0: everything off and grey
    joyOpts.rudder = joyOpts.throttle = joyOpts.ff = joyOpts.di = false;
    for (int id : {20, 30, 40}) {
      view_->disabled.insert(id);
      periphCheck(id, false);
      view_->textColor[id] = grey;
      periphSetButton(id + 1, false);
      view_->textColor[id + 2] = grey;
    }
  }
  for (int id : {30, 40})  // no rudder (bit 0x80) / throttle (0x100): check box off, button and label grey
    if (!(id == 30 ? joyCaps.rudder : joyCaps.throttle)) {
      view_->disabled.insert(id);
      view_->textColor[id] = grey;
      view_->textColor[id + 1] = grey;
      view_->textColor[id + 2] = grey;
    }
}

bool FrontEnd::periphClick(int x, int y) {  // CHECK_BOX toggles, then 0x2B (on) / 0x2C (off)
  for (const Widget& w : view_->dlg.widgets) {
    if (w.tag != 'k' || view_->hidden.count(w.id) || view_->disabled.count(w.id)) continue;
    if (x < w.x || x >= w.x + 16 || y < w.y || y >= w.y + 16) continue;
    const bool on = !view_->checks[w.id];
    periphCheck(w.id, on);
    auto stickOn = [&] {  // FUN_004cf3b0
      joyOpts.stick = true;
      periphSetButton(21, true);
      periphCheck(20, true);
      if (joyCaps.ff) view_->disabled.erase(70);
    };
    switch (w.id) {
      case 20:
        joyOpts.stick = on;
        periphSetButton(21, on);
        if (!on) {
          joyOpts.rudder = joyOpts.throttle = joyOpts.ff = joyOpts.di = false;
          for (int c : {30, 40})
            if (view_->checks[c]) { periphCheck(c, false); periphSetButton(c + 1, false); }
          periphCheck(70, false);
          view_->disabled.insert(70);
        } else if (joyCaps.ff) {
          view_->disabled.erase(70);
          view_->textColor[71] = 0x17FB;  // (16,252,220)
        }
        break;
      case 30: case 40:
        if (!joyCaps.present) break;
        (w.id == 30 ? joyOpts.rudder : joyOpts.throttle) = on;
        periphSetButton(w.id + 1, on);
        if (on && !joyOpts.stick) stickOn();
        break;
      case 70:
        if (joyCaps.present && joyOpts.stick) joyOpts.ff = on;
        break;
      default: break;
    }
    return true;
  }
  return false;
}

// FUN_0040d3c0 / FUN_0040d7e0 / FUN_0040db50 with ECX 0: start (stick: poll FUN_0048d7c0 ok, rudder DAT_0063a348,
// throttle DAT_0063a34c; not while another one runs, DAT_006030d0). The frame handler DAT_0063514c is replaced; a
// window 610 x 200 centred (darkening 50, font 21) shows two texts in (16,252,220) at +40 / +120.
void FrontEnd::calibStart(int kind) {
  if (calib_.kind != 0) return;
  if ((kind == 1 && !joyRaw.ok) || (kind == 2 && !joyCaps.rudder) || (kind == 3 && !joyCaps.throttle)) return;
  calib_ = CalibState{kind, 0, false};
}

namespace {
// texts of the steps (DAT_0060e914..e938 = TEXTS 73..82)
int calibText(int kind, int step, int line) {
  if (kind == 1) return line == 0 ? 73 + step : 74;
  if (kind == 2) return line == 0 ? (step == 0 ? 77 : step == 1 ? 79 : 80) : 78;
  return line == 0 ? 81 + step : 78;
}
}  // namespace

void FrontEnd::calibKey(int k) {
  if (calib_.kind == 0) return;
  joy::Calib& c = joyCalib;
  auto finish = [&](bool ok, int errText) {  // ECX 100 / 0x65: check, then FUN_00427660 or the box + FUN_00427570
    calib_ = CalibState{};
    if (ok) { saveJoyCalib(); return; }
    loadJoyCalib();
    // FUN_004351c0(font 21, darkening 50, pads 30 / 35, white text FUN_00426e90, frame, one text button 84 "O.K."
    // of width 100)
    QuestionStyle st{21, 50, 100, 30, 35, 0xFFFF, true};
    st.buttons = 1;
    st.text1 = 84;
    showQuestion(catalog_.text(errText), [](bool) {}, st);
  };
  if (calib_.kind == 1) {  // FUN_0040d210..: a character event (FUN_0045afc0, types 2/3) -> ECX 100: ends, no save
    if (joy::calibAbortKey(k)) calib_ = CalibState{};  // A182: characters, F1..F12, navigation keys (not modifiers)
    return;
  }
  if (k == kKeyEscape) {  // FUN_0048f560 == 0x1B -> ECX 100: the check with the current values
    if (calib_.kind == 2) finish(c.rMin < c.rC && c.rC < c.rMax, 605);
    else finish(c.zMin < c.zMax, 606);
    return;
  }
  if (k != kKeyReturn || !joyRaw.ok) return;  // 0x0D with a successful poll (FUN_0048d7c0)
  if (calib_.kind == 2) {
    if (calib_.step == 0) c.rMin = joyRaw.r;        // FUN_0040d6a0: a310
    else if (calib_.step == 1) c.rMax = joyRaw.r;   // FUN_0040d710: a324
    else c.rC = joyRaw.r;                           // FUN_0040d780: a2dc
    if (++calib_.step == 3) finish(c.rMin < c.rC && c.rC < c.rMax, 605);
  } else {
    if (calib_.step == 0) c.zMax = joyRaw.z;        // FUN_0040da80: a314 ("Gashebel komplett zurückziehen")
    else c.zMin = joyRaw.z;                         // FUN_0040daf0: a33c
    if (++calib_.step == 2) finish(c.zMin < c.zMax, 606);
  }
}

void FrontEnd::calibFrame() {  // FUN_0040d210 / FUN_0040d2a0 / FUN_0040d330: buttons 1..4 (DAT_0063a7e4 & 0xF)
  if (calib_.kind != 1 || !joyRaw.ok) return;
  joy::Calib& c = joyCalib;
  const bool b = (joyRaw.buttons & 0xF) != 0;
  if (!calib_.pressed) {
    if (!b) return;
    if (calib_.step == 0) { c.xMin = joyRaw.x; c.yMin = joyRaw.y; }       // a334 / a32c
    else if (calib_.step == 1) { c.xMax = joyRaw.x; c.yMax = joyRaw.y; }  // a2e8 / a2f0
    else { c.xC = joyRaw.x; c.yC = joyRaw.y; }                            // a318 / a300
    calib_.pressed = true;
  } else if (!b) {  // released: next step; after the centre ECX 0x65 checks min < max on both axes
    calib_.pressed = false;
    if (++calib_.step < 3) return;
    calib_ = CalibState{};
    if (c.xMin < c.xMax && c.yMin < c.yMax) { saveJoyCalib(); return; }
    loadJoyCalib();
    QuestionStyle st{21, 50, 100, 30, 35, 0xFFFF, true};
    st.buttons = 1;
    st.text1 = 84;
    showQuestion(catalog_.text(83), [](bool) {}, st);
  }
}

void FrontEnd::drawCalib(Framebuffer& fb) {
  if (calib_.kind == 0) return;
  const int bx = (kScreenW - 0x262) / 2, by = (kScreenH - 200) / 2;
  for (int y = by; y < by + 200; ++y)  // FUN_00484e80(0x262, 200, 50): 4 per unit and 8-bit channel
    for (int x = bx; x < bx + 0x262; ++x) {
      uint16_t& p = fb.px[size_t(y) * kScreenW + x];
      const int r = std::max(0, ((p >> 11) << 3) - 200), g = std::max(0, (((p >> 5) & 63) << 2) - 200),
                b = std::max(0, ((p & 31) << 3) - 200);
      p = rgb565(r, g, b);
    }
  const Font* f = ui_.fontId(21);  // FUN_00488fa0(0x15)
  if (!f) return;
  for (int line = 0; line < 2; ++line) {  // Fnt_PrintAt at x + (610 - width) / 2, y + 0x28 / + 0x78
    const std::string t = catalog_.text(calibText(calib_.kind, calib_.step, line));
    ui_.drawText(fb, *f, bx + (0x262 - f->textWidth(t)) / 2, by + (line == 0 ? 0x28 : 0x78), t, 0x17FB);
  }
}

bool FrontEnd::graphicsClick(int x, int y) {
  if (comboClick(x, y)) return true;
  bool* box[5] = {&graphics.ground, &graphics.objects, &graphics.lights, &graphics.visual, &graphics.explosions};
  for (const Widget& w : view_->dlg.widgets) {
    if (view_->hidden.count(w.id)) continue;
    if (w.tag == 'k' && w.id >= 4 && w.id <= 12 && w.id % 2 == 0 && x >= w.x && x < w.x + 16 && y >= w.y && y < w.y + 16) {
      bool& b = *box[(w.id - 4) / 2];  // case 0x2B / 0x2C
      b = !b;
      return true;
    }
    if (w.tag == 'a' && w.id >= 31 && w.id <= 35 && x >= w.x && x < w.x + w.w && y >= w.y && y < w.y + w.h) {
      if (graphics.resolution == 1 && graphics.screen.empty()) graphics.size = w.id - 30;  // case 0x1A (only at 640x480)
      return true;
    }
  }
  return false;
}

void FrontEnd::drawCombo(Framebuffer& fb, const Widget& w) {
  // FUN_005671c0: label w x h with the chosen line in a frame (FUN_00560e00: x-1..x+w, y-1..y+h in the frame colour,
  // label bytes 7..9 = fields 10..12), arrow button DLG\arrdd right of it; texts: label, arrow image, list lines.
  // Font 13, text colour = label bytes 1..3 (fields 4..6)
  const Font* f = ui_.font(13);
  auto fld = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
  auto c565 = [&](size_t i) { return uint16_t((fld(i) >> 3) << 11 | (fld(i + 1) >> 2) << 5 | (fld(i + 2) >> 3)); };
  const uint16_t col = c565(4), frame = c565(10);
  const ComboGeo g = comboGeo(w);
  const int sel = comboLine(w.id);
  const size_t li = size_t(sel) + 2;
  const std::string t = sel >= 0 && li < w.texts.size() ? w.texts[li] : "";
  if (g.gap) {
    for (int ix = w.x - 1; ix <= w.x + g.lw; ++ix) { fb.set(ix, w.y - 1, frame); fb.set(ix, w.y + g.lh, frame); }
    for (int iy = w.y - 1; iy <= w.y + g.lh; ++iy) { fb.set(w.x - 1, iy, frame); fb.set(w.x + g.lw, iy, frame); }
  }
  if (f) ui_.drawText(fb, *f, w.x + 4, w.y + (g.lh - f->height) / 2, t, col);
  if (w.texts.size() > 1)
    if (const Image* a = ui_.image(w.texts[1] + "1D")) ui_.drawImage(fb, *a, w.x + g.lw + g.gap, w.y, true);
  if (comboOpen_ == w.id && f) {
    // list (-3): LIST_BOX of the box fields - rows of the font after the gap, background (8, 8, 8) (fields 30..32)
    // filled, the cursor row inverted, the scroller of the box (FUN_005632d0 / FUN_005659c0 / FUN_0055fd90)
    const DialogView lv = comboListView(w);
    ui_.drawDialog(fb, lv, mx_, my_, now_);
  }
}

void FrontEnd::drawGraphicOptions(Framebuffer& fb) {
  const bool box[5] = {graphics.ground, graphics.objects, graphics.lights, graphics.visual, graphics.explosions};
  const Image* bar[3] = {ui_.image("DLG\\OPTIONS\\BAR0"), ui_.image("DLG\\OPTIONS\\BAR1"), ui_.image("DLG\\OPTIONS\\BAR2")};
  const Font* f = ui_.font(13);
  const uint16_t col = uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (220 >> 3));
  for (const Widget& w : view_->dlg.widgets) {
    if (view_->hidden.count(w.id)) continue;
    if (w.tag == 'k' && w.id >= 4 && w.id <= 12 && w.id % 2 == 0) {
      const bool on = box[(w.id - 4) / 2];
      for (int k = 0; k < 16; ++k) {
        fb.set(w.x + k, w.y, col); fb.set(w.x + k, w.y + 15, col);
        fb.set(w.x, w.y + k, col); fb.set(w.x + 15, w.y + k, col);
        if (on && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, col); fb.set(w.x + 15 - k, w.y + k, col); }
      }
    } else if (w.tag == 'j' && (w.id == 2 || w.id == 20)) {
      drawCombo(fb, w);
    } else if (w.tag == 'a' && w.id >= 31 && w.id <= 35) {  // FUN_004cd300(size, enabled = 640x480)
      const Image* img = w.id - 30 <= graphics.size ? bar[graphics.resolution == 1 && graphics.screen.empty() ? 1 : 2] : bar[0];
      if (img) ui_.drawImage(fb, *img, w.x, w.y, true);
    }
  }
}

void FrontEnd::drawOptions(Framebuffer& fb) {
  if (state_ == State::CodeName && view_) {  // arena combo box 20
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'j' && w.id == 20 && !view_->hidden.count(w.id)) drawCombo(fb, w);
    return;
  }
  if (state_ == State::Options && optionsPage_ == 3 && view_) { drawGraphicOptions(fb); return; }
  if (state_ == State::Options && optionsPage_ == 4 && view_) {
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'j' && w.id == 2 && !view_->hidden.count(w.id)) drawCombo(fb, w);  // schemes
    drawKeySet(fb);
    return;
  }
  if (state_ != State::Options || optionsPage_ != 2 || !view_) return;
  const Image* bar[3] = {ui_.image("DLG\\OPTIONS\\BAR0"), ui_.image("DLG\\OPTIONS\\BAR1"), ui_.image("DLG\\OPTIONS\\BAR2")};
  for (const Widget& w : view_->dlg.widgets)
    if (w.tag == 'j' && w.id == 16 && !view_->hidden.count(w.id)) drawCombo(fb, w);  // sound setting
  for (const Widget& w : view_->dlg.widgets)
    for (int i = 0; i < 3 && !view_->hidden.count(w.id); ++i) {
      const int box = 17 + 17 * i;
      if (w.tag == 'a' && w.id > box && w.id <= box + 16) {  // FUN_004cd300: BAR1/BAR2 below the level, BAR0 above
        const Image* img = w.id - box <= audio.level[i] ? bar[audio.on[i] ? 1 : 2] : bar[0];
        if (img) ui_.drawImage(fb, *img, w.x, w.y, true);
      } else if (w.tag == 'k' && w.id == box) {  // check box (FUN_00567c40): frame + cross when on
        for (int k = 0; k < 16; ++k) {
          fb.set(w.x + k, w.y, 0x07E0); fb.set(w.x + k, w.y + 15, 0x07E0);
          fb.set(w.x, w.y + k, 0x07E0); fb.set(w.x + 15, w.y + k, 0x07E0);
          if (audio.on[i] && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, 0x07E0); fb.set(w.x + 15 - k, w.y + k, 0x07E0); }
        }
      }
    }
}

void FrontEnd::endSessionDormant(float x, float y, float z, float yaw, bool deep) {
  player.dormant = true;
  player.dormantDeep = deep;
  player.seaX = x; player.seaY = y; player.seaZ = z; player.seaYaw = yaw;
  player.dormantSince = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
  save();
  enter(State::MainMenu);
}

void FrontEnd::reviveDemo() {
  player.capsule = false;  // +0x388 = 0
  if (homeCity <= 0) {     // +0x3C1 == 0
    const int c = player.lastHome;
    if (c >= 1 && c <= 4) player.banned &= ~(1 << (c - 1));  // FUN_004bfe90: bit of cities 1..4 only
    player.credits -= 10000;                                  // always (also for 5 / 6)
    homeCity = c;                                             // FUN_004bff00: +0x3C1 = +0x3CE = city
    player.lastHome = c;
    cityJoins.push_back(c);
  }
  startEquipment();  // FUN_004169f0(+0x3C1, -1): demo list (cargo::startEquipment demo)
  if (homeCity >= 1 && homeCity <= 4) salaryBase_ = std::time(nullptr) - player.salaryRest;  // FUN_004c46c0
  save();
}

void FrontEnd::enterCapsuleHome() {
  player.capsule = true;
  static const int kWorld[] = {-1, 3, 0, 1, 2};  // SEL_CITY id -> world city index
  enterCity(homeCity >= 1 && homeCity <= 4 ? kWorld[homeCity] : 0);
  save();
}

// FUN_004c4590 (from the player update FUN_004b66a0 while +0x3E0 != 0 and the home city is 1..4): e = time() - +0x3E0
// (+0x3DC); every full 3600 s pay rank column c6 (+0x1C of the rank, DAT_00642a8c) per hour, money record (home city,
// text 96 "Geld", kind 5 "Sold", unit 3); +0x3E0 += hours * 3600, +0x3DC %= 3600
void FrontEnd::paySalary() {
  if (salaryBase_ == 0 || homeCity < 1 || homeCity > 4) return;
  const long e = long(std::time(nullptr) - salaryBase_);
  player.salaryRest = int(e < 0 ? 0 : e);
  if (e > 0xE0F && online) {  // DAT_005c6010 != 0: FUN_004ad900 with the hours, paid by the answer 0x25 kind 5
    salaryRequests.push_back(uint32_t(e / 3600));
    salaryBase_ += (e / 3600) * 3600;
    player.salaryRest = int(e % 3600);
  } else if (e > 0xE0F) {
    const int r = sarac::rankOf(prizes_, player.points);
    const int pay = (r >= 0 && size_t(r) < prizes_.ranks.size() ? prizes_.ranks[size_t(r)].c[5] : 0) * int(e / 3600);
    player.credits += pay;
    addMoneyRecord(cityNameBySel(homeCity), catalog_.text(96), 5, 3, 0, pay);
    salaryBase_ += (e / 3600) * 3600;
    player.salaryRest = int(e % 3600);
  }
}

// FUN_00472180 (state on the way to the sea, from FUN_00476000 / FUN_00476f90 / FUN_004770f0 / FUN_004772d0 /
// FUN_00477500 / FUN_004775a0): docked in a city (+0x3CC, mode 1) -> rendered city (FUN_00472850) with its name
// (+0x120, font 22, (16,252,220), centred, top 35) and text 37 "Verlasse Andockzone"; else DLG\PODLO with text 38
// "Verlasse Ruhemodus" (+0x3CD == 0) or 223 "Verlasse Außenposten" (outpost +0x3CD; owner +8 == 0 adds "%s %s" 224
// 255 "Außenposten ist deaktiviert" in (255,0,0), centred, top 3 * (130 - font height)). Bar FUN_00471550(-2, text),
// (-1, 80). Then FUN_00471f70 -> FUN_005321a0: +20 (sounds FUN_00459290), FUN_00532f40(1): FUN_00532e50 +10 +10
// (particles, only with "Visuelle Effekte" DAT_005dbd3c), +5 (FUN_00491880), +10 (animals FUN_0047ffe0), +10; terrain
// FUN_00544ca0 and (1, 0) = redraw. The refinery exit (FUN_004788b0 -> FUN_00533a50) has no loading screen.
void FrontEnd::enterSea() {
  SeaLoad l;
  l.active = true;
  if (currentOutpost >= 0) {
    l.text = 223;
    l.deactivated = outpostOwner_ == 0;
  } else if (currentCity >= 0 && !resumeAtSea) {
    l.text = 37;
    l.city = currentCity;
  } else {
    l.text = 38;
  }
  enter(State::World);
  seaLoad_ = l;
  if (l.city >= 0 && renderCity) renderCityBg(l.city);
}

void FrontEnd::renderCityBg(int c) {
  cityBgCity_ = c;
  renderCity(c, cityBg_, cityIds_);
}

void FrontEnd::refreshCityBg() {
  if (renderCity && cityBgCity_ >= 0 && !cityBg_.empty()) renderCity(cityBgCity_, cityBg_, cityIds_);
}

bool FrontEnd::loginBackdrop() const {
  if (!view_) return false;
  std::string b = view_->dlg.background;
  for (char& ch : b) ch = char(std::tolower(static_cast<unsigned char>(ch)));
  return b == "dlg\\podlo" && (!view_->externalBackground || view_->externalBackground == loginScene_);
}

void FrontEnd::setLoginScene(const std::vector<uint16_t>* px) {
  if (!loginBackdrop()) return;
  view_->externalBackground = px;
  loginScene_ = px;
}

void FrontEnd::drawBar(Framebuffer& fb, int textId, int done, int total) {
  const uint16_t white = 0xFFFF, green = uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (200 >> 3));
  for (int x = 49; x < 49 + 542; ++x) { fb.set(x, 399, white); fb.set(x, 399 + 21, white); }
  for (int y = 399; y < 399 + 22; ++y) { fb.set(49, y, white); fb.set(49 + 541, y, white); }
  if (const Font* f = ui_.fontId(22)) {  // FUN_00471550: Fnt_Select(0x16) = ft.faa
    const std::string& t = catalog_.text(textId);
    ui_.drawText(fb, *f, (kScreenW - f->textWidth(t)) / 2, 390 - f->height, t, green);
  }
  const int w = total > 0 ? std::min(done, total) * 540 / total : 0;
  for (int y = 400; y < 420; ++y)
    for (int x = 50; x < 50 + w; ++x) fb.set(x, y, green);
}

void FrontEnd::radioPrivatePoll() {
  subRestore();
  // CHAT_EPC: the timer 0x4e4190 (10000 ms, FUN_004997a0 in event 0xD) ends the dialog while it is on top (id 0x16)
  if (sub_ && sub_->kind == kSubPrivLeft && now_ - sub_->openedMs >= 10000) endSub();
  // the waiting / invitation dialogs stand over any open dialog: FUN_004796e0 / FUN_004797e0 -> FUN_00435070 pushes
  // them on the dialog stack (A237); the OK box is on the same stack (FUN_004357a0 -> FUN_00434de0 ->
  // FUN_00430f50), so they open over it too
  if (!privateDialogOpen() || !radioLink_.priv || !radioLink_.radio) return;
  PrivateChat& p = *radioLink_.priv;
  const uint16_t red = uint16_t((200 >> 3) << 11);
  // waiting dialog (FUN_004e45a0): open -> 1 = 19 "Ruf Deine Party zusammen", OK 3 hidden; 0x26 n < 10 -> 2 = n;
  // n > 10 -> 1 = 20 / 21 / 22 in (200,0,0), 2 = "", OK shown
  const int w = p.waitCode();
  if (w >= 0) {
    // Chat_OpenPrivate FUN_004e4b00: CHAT_PRS at sea, CHAT_PRC with DAT_005dbd44 (a city)
    if (!findSub(kSubPrivWait))
      pushSub(radioAtSea() ? "DLG\\CHAT\\CHAT_PRS.DLG" : "DLG\\CHAT\\CHAT_PRC.DLG", kSubPrivWait);
    if (SubDialog* s = findSub(kSubPrivWait)) {
      DialogView& v = s->view;
      if (w < 10) {
        v.textOverride[1] = catalog_.text(19);
        v.textColor.erase(1);
        v.textOverride[2] = std::to_string(w);
        v.hidden.insert(3);
      } else {
        v.textOverride[1] = catalog_.text(w < 20 ? 20 : w < 30 ? 21 : 22);
        v.textColor[1] = red;
        v.textOverride[2] = "";
        v.hidden.erase(3);
      }
    }
  } else {
    dropSub(kSubPrivWait);
  }
  // FUN_004796e0 / FUN_004797e0: with the radio screen on top (id 0x14 / DAT_005dbd40 & 2) Chat_Handler(ECX = 0, arg
  // 0x29) -> Ui_SetFocus(0) (asm 0x4796f0, 0x4e8b27): the input field loses the focus before the dialog opens
  auto radioUnfocus = [&] {
    if (!sub_ && state_ == State::RadioScreen && view_) view_->focusInput = -1;
  };
  // invitation (FUN_004796e0 -> CHAT_PRV, FUN_004e4c10): 0xD 4 = the inviter's name, 4..7 centred by spaces, the block
  // of 2..7 centred in the area of the open dialog (FUN_00479730); 0x11 dark box with a frame; 0x27 7 = seconds + 1
  if (p.inviteDialog()) {
    if (!findSub(kSubPrivInvite)) {
      radioUnfocus();
      chatAreaUpdate();
      pushSub("DLG\\CHAT\\CHAT_PRV.DLG", kSubPrivInvite);
      if (sub_ && sub_->kind == kSubPrivInvite) {
        sub_->view.textOverride[4] = p.inviterName();
        placeChatBlock(sub_->view, 4, 2, {2, 3, 4, 5, 6, 7}, {4, 5, 6, 7});
        sub_->frameX = sub_->frameY = 4;
        sub_->frameBottom = 2;
        sub_->openedMs = now_;
      }
    }
    if (SubDialog* s = findSub(kSubPrivInvite))
      s->view.textOverride[7] = centredBySpaces(s->view, 7, std::to_string(p.inviteSeconds() + 1));
  } else {
    dropSub(kSubPrivInvite);
  }
  // party left (FUN_004797e0 -> CHAT_EPC, FUN_004e41c0): 0xD 1 and 2 centred, block of 1..3 centred like CHAT_PRV,
  // 10-s timer 0x4e4190 ends it while it is on top; 0x11 frame from 2 (left, width), 1 (top), 3 (bottom)
  if (p.partyLeftDialog() && !findSub(kSubPrivLeft)) {
    p.partyLeftShown();
    radioUnfocus();
    chatAreaUpdate();
    pushSub("DLG\\CHAT\\CHAT_EPC.DLG", kSubPrivLeft);
    if (sub_ && sub_->kind == kSubPrivLeft) {
      placeChatBlock(sub_->view, 2, 3, {1, 2, 3}, {1, 2});
      sub_->frameX = 2;
      sub_->frameY = 1;
      sub_->frameBottom = 3;
      sub_->openedMs = now_;
    }
  }
  // entering a room: Chat_Handler 0x2E with DAT_00642f20 == 100 -> Chat_SetTab(0x1E)
  if (state_ != State::RadioScreen) return;
  const int room = radioLink_.radio->privateChannel();
  if (room != radioPrivSeen_) {
    radioPrivSeen_ = room;
    if (room) radioPageSet(30);
    else radioRefresh();
  }
}

void FrontEnd::update(uint32_t nowMs) {
  now_ = nowMs;
  if (refAccWaitMs_ && nowMs - refAccWaitMs_ > 10000) {  // FUN_004faa50: 0x2711 ms without an answer -> text 290
    refAccWaitMs_ = 0;
    refAccPending_ = 0;
    if (state_ == State::Refinery) showOkBox(catalog_.text(290));
  }
  radioPrivatePoll();
  scrollTick();
  if (state_ == State::World) paySalary();
  if (seaLoading()) {  // one FUN_005321a0 step per frame (our world is already loaded)
    std::vector<int> steps = {20};
    if (graphics.visual) { steps.push_back(10); steps.push_back(10); }
    for (int v : {5, 10, 10}) steps.push_back(v);
    if (seaLoad_.step < int(steps.size())) seaLoad_.done = std::min(80, seaLoad_.done + steps[size_t(seaLoad_.step++)]);
    else seaLoad_.active = false;
  }
  if (state_ == State::Intro) {
    // FUN_00474b00: FUN_00471550(-1, 300), then after each load +5 (FUN_0044f330), +3 (player classes, FUN_0040de10,
    // FUN_004aeb00, FUN_004c4d00), +3 (object lists FUN_00544520), +3 (FUN_004b5ac0/4b6480/4c5460), +3 (cities
    // FUN_004212a0, FUN_00422460, FUN_0052cac0), then FUN_00530f60 (terrain FUN_00543f70 -> Trn_Load FUN_00539760:
    // +15 after the heights, +3 per ground texture of SARAC.GT$; +5 trn\surface, +5 trn\gradient; FUN_005338c0 for
    // the 6 cities: +1 per city object) and +2. FUN_00471550(1, 0) only redraws (asm 0x4716b2); the total is capped
    // at 300 (asm 0x471660). Then FUN_00473fd0 (AVI\SARAC.AVI, not in the installation) and CODENAME without waiting.
    // One step per frame; the step of FUN_00530f60 builds our world in one block (its intermediate states are not
    // drawn - they only exist while the original loads).
    switch (introStep_++) {
      case 0: introDone_ += 5; break;
      case 1: case 2: case 3: case 4: introDone_ += 3; break;
      case 5: {
        const auto tex = loadTextLines(vfs_, vfs_.local("TRN\\SARAC.TTT"));
        int objects = 0;
        for (const City& c : loadAllCities(vfs_)) objects += int(c.objects.size());
        if (preloadWorld) preloadWorld();
        introDone_ = std::min(300, introDone_ + 15 + 3 * (tex ? int(tex->size()) : 0) + 5 + 5 + objects);
        break;
      }
      case 6: introDone_ = std::min(300, introDone_ + 2); break;
      default: enter(State::CodeName);
    }
  }
}

void FrontEnd::draw(Framebuffer& fb) {
  fb.clear();
  applyDescribe();
  if (state_ == State::Intro) {
    // State_Intro FUN_00474b00 = loading screen: DLG\\PODLO (FUN_00471410), German version DLG\\logo at (481, 0)
    // (FUN_00484340), progress bar FUN_00471550 ("DrawLoadGameProgressBar"): white frame (49,399) 542x22
    // (FUN_00483850), text 36 "Lade Projekt S.A.R.A.C." in font 22, centred, bottom at y 390, colour (16,252,200);
    // fill (50,400) 20 px high, 540 * done / 300 wide (steps see update()). No fade.
    if (const Image* bg = ui_.image("DLG\\PODLO")) ui_.drawImage(fb, *bg, 0, 0, false);
    if (vfs_.edition() == Edition::German)  // FUN_00474b00: the logo only in the German edition (DAT_00639754 == 2)
      if (const Image* logo = ui_.image("DLG\\logo")) ui_.drawImage(fb, *logo, 481, 0, true);
    drawBar(fb, 36, introDone_, 300);
    return;
  }
  if (seaLoading()) {
    if (seaLoad_.city >= 0 && cityBg_.size() == size_t(kScreenW) * kScreenH) {
      std::copy(cityBg_.begin(), cityBg_.end(), fb.px.begin());
      if (const Font* f = ui_.fontId(22)) {
        const std::string n = cityName(seaLoad_.city);
        ui_.drawText(fb, *f, (kScreenW - f->textWidth(n)) / 2, 35, n,
                     uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (220 >> 3)));
      }
    } else if (const Image* bg = ui_.image("DLG\\PODLO")) {
      ui_.drawImage(fb, *bg, 0, 0, false);
    }
    if (seaLoad_.deactivated)
      if (const Font* f = ui_.fontId(22)) {
        const std::string t = catalog_.text(224) + " " + catalog_.text(255);
        ui_.drawText(fb, *f, (kScreenW - f->textWidth(t)) / 2, 3 * (130 - f->height), t, uint16_t(0xF800));
      }
    drawBar(fb, seaLoad_.text, seaLoad_.done, 80);
    return;
  }
  if (view_) ui_.drawDialog(fb, *view_, mx_, my_, now_);
  if (state_ == State::Refinery && refinery.own && refScreen_ == RefineryScreens::Screen::Map && view_) {
    // FUN_0050ecc0 0xF: DLG\NAVIG\gamemap in window 870 (15,18 450x450). Cities (asm 0x50efb2): colour FUN_004223b0
    // (own blue, at war / banned red, else green), only drawn when not green, as the 11x11 ellipse FUN_0047e6b0 (same
    // as FUN_00443ce0) at window origin + city +0x10/+0x14. Refinery (asm 0x50f015): (0,0,255) 2 px wide cross
    // (FUN_00465b30 lines (x-3..x+2, y / y-1), (x / x-1, y-3..y+2)); player (DAT_005dbd44 == 0): (255,0,0) cross +-2.
    // World -> window: FUN_0050f8b0 x = W/2 + trunc(W*x/4096/1024), y = H/2 - trunc(H*z/4096/1024)
    const int ox = 15, oy = 18;
    if (const Image* map = ui_.image("DLG\\NAVIG\\gamemap")) ui_.drawImage(fb, *map, ox, oy, false);
    auto toMap = [&](float wx, float wz, int& px, int& py) {
      px = ox + 225 + int(std::trunc(450.0 * double(int(wx)) / 4194304.0));
      py = oy + 225 - int(std::trunc(450.0 * double(int(wz)) / 4194304.0));
    };
    if (cosTable_.empty()) {
      cosTable_.resize(0x401);
      if (!vfs_.readExe(0x5C7B04, cosTable_.data(), cosTable_.size() * 2))
        for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * 6.283185307179586 / 4096.0));
    }
    for (int i = 0; i < 4; ++i) {
      const int sel = i + 1;
      if (sel != homeCity && !((player.banned >> i) & 1)) continue;  // green: not drawn
      const uint16_t c = sel == homeCity ? 0x001F : 0xF800;
      const int px = ox + refinery.cityMap[size_t(i)][0], py = oy + refinery.cityMap[size_t(i)][1];
      int ex0 = 0, ey0 = 0;
      for (int a = 1; a < 0x3ff; ++a) {  // FUN_0047e6b0(11, 11, 1): rx = ry = 5
        const int ex = cosTable_[size_t(0x400 - a)] * 5 >> 10, ey = cosTable_[size_t(a)] * 5 >> 10;
        if (ex == ex0 && ey == ey0) continue;
        fb.set(px + ex, py - ey, c); fb.set(px - ex, py - ey, c); fb.set(px - ex, py + ey, c); fb.set(px + ex, py + ey, c);
        ex0 = ex; ey0 = ey;
      }
    }
    {
      int px, py;
      toMap(refinery.x, refinery.z, px, py);
      for (int k = -3; k <= 2; ++k) {
        fb.set(px + k, py, 0x001F); fb.set(px + k, py - 1, 0x001F);
        fb.set(px, py + k, 0x001F); fb.set(px - 1, py + k, 0x001F);
      }
    }
    if (refinery.showPlayer) {
      int px, py;
      toMap(refinery.playerX, refinery.playerZ, px, py);
      for (int k = -2; k <= 2; ++k) { fb.set(px + k, py, 0xF800); fb.set(px, py + k, 0xF800); }
    }
  }
  if (state_ == State::Refinery && refinery.own && refScreen_ == RefineryScreens::Screen::Hub && view_ &&
      homeCity >= 1 && homeCity <= 4)
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'k' && w.id == 511) {  // check box (FUN_00567c40): frame + cross when on (+0x4C = +0x78 != 0)
        const bool on = player.refinery(refinery.index).autoTransport;
        for (int k = 0; k < 16; ++k) {
          fb.set(w.x + k, w.y, 0x07E0); fb.set(w.x + k, w.y + 15, 0x07E0);
          fb.set(w.x, w.y + k, 0x07E0); fb.set(w.x + 15, w.y + k, 0x07E0);
          if (on && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, 0x07E0); fb.set(w.x + 15 - k, w.y + k, 0x07E0); }
        }
      }
  if ((state_ == State::Department || state_ == State::CombatSarac) && yardActive_ && renderModel && view_) {  // FUN_00491340
    for (const auto& w : view_->dlg.widgets)
      if (w.id == 1 && w.w > 0 && w.h > 0) {
        const int sel = std::clamp(yard_.selected(), 0, std::max(0, int(classes_.size()) - 1));
        if (classes_.empty() || classes_[size_t(sel)].model.empty()) break;
        std::vector<uint16_t> px;
        renderModel(classes_[size_t(sel)].model, double(now_), w.w, w.h, px);
        for (int y = 0; y < w.h; ++y)
          for (int x = 0; x < w.w && size_t(y * w.w + x) < px.size(); ++x) fb.set(w.x + x, w.y + y, px[size_t(y * w.w + x)]);
        break;
      }
  }
  if (state_ == State::City && view_) {  // department labels (FUN_004c8a30 event 0x11, sent by Dialog_Draw FUN_004334d0)
    // Every element of DAT_005c9b24 (regions 1-6, 11-13, 21-23, 31-33, 41-43) gets its label on each redraw:
    // < 11 text 46 "Andockzone", < 21 47, < 31 48, < 41 49, < 51 317 (shipyard only in the home city or between two
    // pirate cities). Font 13 (DAT_005c9b18), colour (255,255,0), centred in the element box, kept 5 px inside the
    // screen (asm 0x4c8d82..0x4c8e31). Elements without a mask region (position 320,240) are skipped.
    static constexpr int kLabelled[] = {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 31, 32, 33, 41, 42, 43};
    if (const Font* f = ui_.fontId(13))
      for (int id : kLabelled) {
        const std::string name = id <= 10 ? catalog_.text(46) : id <= 20 ? catalog_.text(47)
                               : id <= 30 ? catalog_.text(48) : id <= 40 ? catalog_.text(49)
                               : shipyardHere() ? catalog_.text(317) : std::string();
        int x0, y0, x1, y1;
        if (name.empty() || !ui_.maskBox(*view_, id, x0, y0, &x1, &y1)) continue;
        const int w = x1 - x0 + 1, h = y1 - y0 + 1, tw = f->textWidth(name);
        int x = x0 + w / 2 - tw / 2, y = y0 + h / 2 - f->height / 2;
        if (x < 5) x = 5;
        if (x + tw > kScreenW - 5) x = kScreenW - tw - 5;
        if (y < 5) y = 5;
        if (y + f->height > kScreenH - 5) y = kScreenH - f->height - 5;
        ui_.drawText(fb, *f, x, y, name, 0xFFE0);
      }
  }
  if (state_ == State::RadioScreen && view_) {
    // A54: Chat_Handler event 0x11 (asm 0x4e9c16..0x4e9c70): Gfx_FillRect a 1-pixel line in Gfx_Rgb(8,172,16)
    // under the head - at sea (+0x3CC == 0) (30,170) 431 wide, docked in a city (70,186) 369 wide
    const uint16_t green = uint16_t(((8 & 0xf8) << 8) | ((172 & 0xfc) << 3) | (16 >> 3));
    const bool city = radioLink_.inCity && currentCitySel() != 0;
    const int lx = city ? 0x46 : 0x1E, ly = city ? 0xBA : 0xAA, lw = city ? 0x171 : 0x1AF;
    for (int x = lx; x < lx + lw && x < kScreenW; ++x) fb.set(x, ly, green);
  }
  if (state_ == State::Navigation && navMarkers) {
    // markers of the map object DAT_006412d4 (FUN_004a1220, drawn by the world): PHOTO / GO_DORM FUN_004a1260,
    // AUTOPILO / TELEPORT FUN_004a1820 (with the navigation point)
    const int mode = nav.camera ? 0 : nav.dormant ? 2 : 1;
    navMarkers(fb.data(), 0, 15, mode, nav.camera ? selectedCamera : -1, nav.navSet && !nav.camera, nav.navX, nav.navZ);
  }
  if (state_ == State::World) {
    // the sea itself is drawn by the world (platform/main.cpp); without one only the background remains
    if (const Image* bg = ui_.image("DLG\\city")) ui_.drawImage(fb, *bg, 0, 0, false);
  }
  if (state_ == State::NetLost) drawNetLost(fb);
  if (!error_.empty()) {
    if (const Font* f = ui_.font(13)) ui_.drawText(fb, *f, 10, 460, error_, 0xF800);
  }
  drawOptions(fb);
  if (licence_) ui_.drawDialog(fb, *licence_, mx_, my_, now_);
  drawSub(fb);  // window darkening 'o' (+0x60, FUN_00484e80: 4 per unit and 8-bit channel) over its rectangle
  if (navMsg_) {  // FUN_004d7560 0x0D: info area (463,94) 165x172 filled (4,4,4) (FUN_00483700), then var_dlg
    for (int y = 94; y < 94 + 172; ++y)
      for (int x = 463; x < 463 + 165; ++x) fb.set(x, y, uint16_t((4 >> 3) << 11 | (4 >> 2) << 5 | (4 >> 3)));
    ui_.drawDialog(fb, navMsg_->view, mx_, my_, now_);
  }
  drawCalib(fb);
  if (!okBox_.empty()) {
    const BoxLayout b = boxLayout();
    const bool yesNo = boxKind_ == BoxKind::YesNo;
    // window background: FUN_004334d0 -> FUN_00484e80(EDX darkening): 100 -> black, 15 -> each channel - 60
    const int dark = (yesNo ? qStyle_.dark : 100) * 4;
    auto darken = [&](int x0, int y0, int w, int h) {
      for (int y = std::max(0, y0); y < std::min(kScreenH, y0 + h); ++y)
        for (int x = std::max(0, x0); x < std::min(kScreenW, x0 + w); ++x) {
          uint16_t& p = fb.px[size_t(y) * kScreenW + x];
          const int r = std::max(0, ((p >> 11) << 3) - dark), g = std::max(0, (((p >> 5) & 63) << 2) - dark),
                    bl = std::max(0, ((p & 31) << 3) - dark);
          p = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (bl >> 3));
        }
    };
    auto frame = [&](int x0, int y0, int w, int h, int t, uint16_t light, uint16_t shade) {  // FUN_00483970
      for (int i = 0; i < t; ++i) {
        for (int x = x0 + i; x < x0 + w - i; ++x) { fb.set(x, y0 + i, light); fb.set(x, y0 + h - 1 - i, shade); }
        for (int y = y0 + i; y < y0 + h - i; ++y) { fb.set(x0 + i, y, light); fb.set(x0 + w - 1 - i, y, shade); }
      }
    };
    const uint16_t white = 0xFFFF, grey = uint16_t((128 >> 3) << 11 | (128 >> 2) << 5 | (128 >> 3));
    darken(b.x, b.y, b.w, b.h);
    // FUN_00435d80 event 0x12: lines centred at y + vpad + 2 * i * font height; frame 1 px: OK box (0,200,0) on both
    // sides, yes/no box DAT_005dfd3e.. (white / grey)
    const uint16_t green = uint16_t((200 >> 2) << 5);
    if (yesNo) { if (qStyle_.frame) frame(b.x, b.y, b.w, b.h, 1, white, grey); }
    else frame(b.x, b.y, b.w, b.h, 1, green, green);
    if (const Font* f = ui_.fontId(yesNo ? qStyle_.font : 13)) {
      const uint16_t col = yesNo ? qStyle_.colour : uint16_t(0xF800);
      const int vpad = yesNo ? qStyle_.vpad : 20;
      for (size_t i = 0; i < b.lines.size(); ++i)
        ui_.drawText(fb, *f, b.x + (b.w - f->textWidth(b.lines[i])) / 2, b.y + vpad + 2 * int(i) * b.fontH, b.lines[i],
                     col);
      if (yesNo) {  // text buttons FUN_0055db20: frame 2, darkening 15, white text (+0x4C = 255,255,255)
        const std::string t[2] = {catalog_.text(qStyle_.text1), catalog_.text(qStyle_.text2)};
        for (int i = 0; i < b.buttons; ++i) {
          darken(b.bx[i], b.by, b.bw[i], b.bh);
          if (boxPressed_ == i) frame(b.bx[i], b.by, b.bw[i], b.bh, 2, grey, white);  // pressed: swapped (FUN_0055e0a0)
          else frame(b.bx[i], b.by, b.bw[i], b.bh, 2, white, grey);
          const int tw = f->textWidth(t[i]);
          ui_.drawText(fb, *f, b.bx[i] + 2 + std::max(0, (b.bw[i] - 4 - tw) / 2), b.by + (b.bh - f->height) / 2, t[i],
                       white);
        }
      }
    }
    if (!yesNo) {  // image buttons DLG\G_OK / DLG\G_CANC (1D, 1P under the mouse like the other image buttons)
      const char* names[2] = {"DLG\\G_OK", "DLG\\G_CANC"};
      for (int i = 0; i < b.buttons; ++i) {
        // FUN_0055d0e0: "<name>1D" normally, "<name>1P" while pressed (+0x34); no hover picture
        const Image* img = ui_.image(std::string(names[i]) + (boxPressed_ == i ? "1P" : "1D"));
        if (!img) img = ui_.image(std::string(names[i]) + "1D");
        if (img) ui_.drawImage(fb, *img, b.bx[i], b.by, true);
      }
    }
  }
  drawSubOverOk(fb);
}

FrontEnd::BoxLayout FrontEnd::boxLayout() {
  BoxLayout b;
  const bool yesNo = boxKind_ == BoxKind::YesNo;
  const Font* f = ui_.fontId(yesNo ? qStyle_.font : 13);  // ECX -> Fnt_Select (FUN_00488fa0)
  b.fontH = f ? f->height : 13;
  for (size_t p = 0;;) {  // FUN_004357a0: lines split at '\n' only
    const size_t q = okBox_.find('\n', p);
    b.lines.push_back(okBox_.substr(p, q == std::string::npos ? std::string::npos : q - p));
    if (q == std::string::npos) break;
    p = q + 1;
  }
  int maxW = 0;
  for (const std::string& l : b.lines) maxW = std::max(maxW, f ? f->textWidth(l) : int(l.size()) * 7);
  const int n = int(b.lines.size()), vpad = yesNo ? qStyle_.vpad : 20, hpad = yesNo ? qStyle_.hpad : 25;
  if (yesNo) {
    b.buttons = qStyle_.buttons;
    b.bw[0] = b.bw[1] = qStyle_.buttonW;
    b.bh = b.fontH * 3 / 2;
  } else {
    b.buttons = boxKind_ == BoxKind::OkCancel ? 2 : 1;
    const char* names[2] = {"DLG\\G_OK1D", "DLG\\G_CANC1D"};
    for (int i = 0; i < b.buttons; ++i) {
      const Image* img = ui_.image(names[i]);
      b.bw[i] = img ? img->width : 60;
      b.bh = std::max(b.bh, img ? img->height : 20);
    }
  }
  const int bwAll = b.buttons == 2 ? b.bw[0] + 30 + b.bw[1] : b.bw[0];
  b.w = std::max(maxW, bwAll) + 2 * hpad;
  b.h = (2 * n - 1) * b.fontH + 3 * vpad + b.bh;
  int ax = 0, ay = 0, aw = kScreenW, ah = kScreenH;  // FUN_004351c0: centred on the screen
  if (!yesNo) {  // FUN_004357a0 callers' areas
    std::array<int, 4> a{26, 38, 410, 290};  // refinery screens (React8/9), City_LeaveChecks
    if (state_ == State::Department) a = meetActive_ ? std::array<int, 4>{70, 170, 370, 275}   // Chat_Handler
                                                         : std::array<int, 4>{66, 28, 310, 280};  // shop/dock/yard
    else if (state_ == State::City) a = {20, 100, 600, 280};        // City_DepartmentHandler
    else if (state_ == State::Navigation) a = {70, 100, 370, 275};  // NavigScreenFunc / TeleportScreenFunc
    // Chat_Handler at sea (DAT_005dbd44 == 0) 0x1E/0x9A/0x1B4/0x109, in a city 0x46/0xAA/0x172/0x113
    else if (state_ == State::RadioScreen)
      a = radioLink_.inCity ? std::array<int, 4>{70, 170, 370, 275} : std::array<int, 4>{30, 154, 436, 265};
    ax = a[0], ay = a[1], aw = a[2], ah = a[3];
  }
  b.x = (aw - b.w) / 2 + ax;
  if (b.x + b.w > kScreenW) b.x = kScreenW - b.w - 10;
  b.y = (ah - b.h) / 2 + ay;
  b.by = b.y + (2 * n - 1) * b.fontH + 2 * vpad;
  b.bx[0] = b.buttons == 2 ? (b.w - b.bw[1] - b.bw[0] - 30) / 2 + b.x : (b.w - b.bw[0]) / 2 + b.x;
  b.bx[1] = b.bx[0] + 30 + b.bw[0];
  return b;
}

// "Spiel" (State_MainMenuDone 0x476c80, 4): returning agents go straight to their home city, new ones see the titles
void FrontEnd::startGame() {
  if (mode == GameMode::TeamCombat || mode == GameMode::FreeForAll) {
    startCombat();
    return;
  }
  returningAgent = false;
  if (!saveDir.empty())
    if (auto sv = readSave(saveDir / saveFileName(playerName))) {
      player = sv->player;
      {
        const std::vector<int> cargo = player.cargo;  // keep the saved bays
        loadShip();
        for (size_t i = 0; i < cargo.size() && i < player.cargo.size(); ++i) player.cargo[i] = cargo[i];
      }
      for (const auto& [slot, dmg] : sv->deviceDamage) player.ship.setDamage(slot, dmg);
      for (const auto& e : sv->armor)
        if (const CatalogItem* it = catalog_.find(e.itemId)) {
          ShipSystems::Armor a = ShipSystems::armorFromItem(*it);
          if (a.type >= 0 && player.ship.installArmor(e.slot, a)) {
            for (int l = 0; l < 6; ++l)
              if (e.upgrades >> l & 1) player.ship.applyUpgrade(e.slot, l);
            if (const ShipSystems::Armor* ia = player.ship.armor(e.slot))
              player.ship.setArmorDamage(e.slot, std::min(std::max(0, e.damage), ia->max));
          }
        }
      for (const auto& e : sv->tanks)
        if (const CatalogItem* it = catalog_.find(e.itemId)) {
          ShipSystems::Tank t = ShipSystems::tankFromItem(*it);
          t.fill = std::clamp(e.fill, 0, t.max);
          t.damage = std::clamp(e.damage, 0, t.maxDamage);
          player.ship.installTank(e.slot, t);
        }
      if (!sv->hasTanks) installStartTanks();  // saves from before life support
      homeCity = sv->homeCity;
      returningAgent = true;
    }
  if (returningAgent && player.dormant) {  // FUN_00476000: not in a city -> straight into the world
    resumeAtSea = true;
    enterSea();
  } else if (returningAgent) enterCity(homeCity == 1 ? 3 : homeCity == 2 ? 0 : homeCity == 3 ? 1 : 2);
  else { newAgent(); enter(State::Titles); }
}

void FrontEnd::openServerPrompt() {
  if (state_ != State::CodeName) return;
  sp_ = {};
  sp_.active = true;
  sp_.text = netAddress;
  for (size_t i = 0; i < favorites.size(); ++i)
    if (favorites[i] == netAddress) sp_.fav = int(i);
}

// A309: the keys of the server prompt (F2 opens it on CODENAME)
void FrontEnd::serverKey(int k) {
  if (!sp_.active) {
    if (k == kKeyF2) openServerPrompt();
    return;
  }
  const int n = int(favorites.size());
  if (k == kKeyEscape || k == kKeyF2) {
    sp_ = {};
  } else if (k == kKeyUp && n > 0) {  // the next older saved server
    sp_.fav = std::min(sp_.fav + 1, n - 1);
    sp_.text = favorites[size_t(sp_.fav)];
    sp_.note.clear();
  } else if (k == kKeyDown && n > 0) {
    sp_.fav = std::max(sp_.fav - 1, -1);
    sp_.text = sp_.fav >= 0 ? favorites[size_t(sp_.fav)] : std::string();
    sp_.note.clear();
  } else if (k == kKeyDelete && sp_.fav >= 0 && sp_.fav < n) {  // forget the saved server shown
    favorites.erase(favorites.begin() + sp_.fav);
    favoritesChanged_ = true;
    sp_.fav = -1;
    sp_.text.clear();
  } else if (k == kKeyBackspace && !sp_.text.empty()) {
    sp_.text.pop_back();
    sp_.fav = -1;
    sp_.note.clear();
  } else if (k == kKeyReturn) {
    const std::string a = sp_.text;
    if (!a.empty() && validServer && !validServer(a)) {
      sp_.note = "server.invalid";
      return;
    }
    netAddress = a;
    if (!a.empty()) {
      std::erase(favorites, a);
      favorites.insert(favorites.begin(), a);
      if (favorites.size() > kMaxFavorites) favorites.resize(kMaxFavorites);
      favoritesChanged_ = true;
    }
    spDone_ = a;
    sp_ = {};
    if (view_) {  // A213: the arena combo only with a server
      if (a.empty()) view_->hidden.insert(20);
      else view_->hidden.erase(20);
    }
  }
}

void FrontEnd::netLost() {
  if (state_ == State::NetLost) return;
  enter(State::NetLost);
}

// FUN_00474600: the n lines centred in font 21 (FUN_00488fa0(0x15)), the first at (480 - (height + 10) * n) / 2, one
// every height + 10 pixels, colour FUN_0045c500 (16, 252, 220); the connection lost: 183, 184 (FUN_00474200)
void FrontEnd::drawNetLost(Framebuffer& fb) {
  const Font* f = ui_.fontId(21);
  if (!f) return;
  const int lines[] = {183, 184};
  const int step = f->height + 10;
  int y = (kScreenH - step * int(std::size(lines))) / 2;
  for (int id : lines) {
    const std::string t = catalog_.text(id);
    ui_.drawText(fb, *f, (kScreenW - f->textWidth(t)) / 2, y, t, 0x17FB);
    y += step;
  }
}

void FrontEnd::netProgress(NetStep st, const std::string& reason) {
  if (state_ != State::NetEnter || !view_) return;
  const int show = st == NetStep::ConnectOk ? 1 : st == NetStep::ConnectFailed ? 2 : st == NetStep::LoginOk ? 3 : 4;
  view_->hidden.erase(show);
  if (st == NetStep::ConnectFailed || st == NetStep::LoginFailed) {
    netFailed_ = true;
    closePassword();
    view_->hidden.insert(7);  // no more "Warte..."
    if (!reason.empty()) error_ = reason;
  }
}

// A303: the password prompt of the login. The characters stay UTF-8 (they are not shown in the game's font).
void FrontEnd::closePassword() {
  for (std::string* s : {&pwText_, &pwFirst_, &pwOld_}) {
    std::fill(s->begin(), s->end(), '\0');
    s->clear();
  }
  pw_ = {};
}

void FrontEnd::askPassword(bool newAccount) {
  if (state_ != State::NetEnter || netFailed_) return;
  closePassword();
  pw_.active = true;
  pw_.newAccount = newAccount;
}

void FrontEnd::passwordEntered() {
  const bool fresh = pw_.newAccount || pw_.change;  // a password that is set now (A303 / A310)
  if (pw_.chars < kMinPassword && fresh && !pw_.repeat) {
    pw_.note = "login.short";
    return;
  }
  if (pwText_.empty()) return;
  if (fresh && !pw_.repeat) {  // typed twice: a slip would lock the agent
    pwFirst_ = pwText_;
    pwText_.clear();
    pw_.repeat = true;
    pw_.note.clear();
    pw_.chars = 0;
    return;
  }
  if (fresh && pwText_ != pwFirst_) {
    if (pw_.change) {  // A310: the new password again (the old one is kept)
      pwText_.clear();
      pwFirst_.clear();
      pw_.repeat = false;
      pw_.chars = 0;
    } else {
      askPassword(true);
    }
    pw_.note = "login.differs";
    return;
  }
  if (pw_.change) {
    pwDone_ = pwOld_;
    pwNewDone_ = pwText_;
  } else {
    pwDone_ = pwText_;
  }
  closePassword();
}

void FrontEnd::netOnline(GameMode serverMode) {
  if (state_ != State::NetEnter) return;
  mode = serverMode;  // the server decides the game (**assumption** A213)
  startGame();
}

void FrontEnd::startCombat() {
  // Main_StartGameResume FUN_00476000: 0x82 -> FUN_00476d90 (SEL_CITY.DLG, team = chosen city, State_SelectCityDone
  // FUN_00476db0 -> FUN_0047a4d0), 0x83 -> FUN_0047a4d0 (CSARAC.DLG); a fresh combat player (Game_StartMode
  // FUN_00475350 FUN_0040de10), no save game
  newAgent();
  returningAgent = false;
  enter(mode == GameMode::TeamCombat ? State::SelectCity : State::CombatSarac);
}

void FrontEnd::combatToSea() {
  // FUN_004cbad0 returns 0 -> next state FUN_00472180; the platform puts the SARAC into the arena
  yardActive_ = false;
  currentCity = -1;
  currentOutpost = -1;
  resumeAtSea = true;
  enterSea();
}

void FrontEnd::openRadioScreen(const RadioLink& l) {
  radioLink_ = l;
  radioPage_ = 30;
  enter(State::RadioScreen);
}

// FUN_004e8ad0 0x2E / 0x15 (DAT_0062009c = 0x2E): the screen ends; at sea (DAT_005dbd44 == 0) back to the sea, in a
// city the department dialog SEL_DEP takes over again (A54)
void FrontEnd::radioLeave() {
  if (radioLink_.inCity) {
    radioLink_.inCity = false;
    enter(State::City);  // like leaveDepartment
    return;
  }
  enter(State::World);
}

// FUN_004e7b50: the old page's list / head / pressed picture go, the new page's come; animated title 1..3 per page
void FrontEnd::radioPageSet(int page) {
  if (!view_) return;
  radioPage_ = page;
  for (int q = 30; q <= 32; ++q) {
    const bool on = q == page;
    const int k = q - 30;
    for (int id : {q, 33 + k, 40 + k}) {
      if (on) view_->hidden.erase(id);
      else view_->hidden.insert(id);
    }
    if (on) view_->hidden.insert(37 + k);
    else view_->hidden.erase(37 + k);
    if (on) view_->hiddenFlicks.erase(k + 1);
    else view_->hiddenFlicks.insert(k + 1);
  }
  // search (EDIT 60 name, LIST_BOX 61 "Suche Agenten") belongs to the "Teilnehmer" page; FUN_004e7b50 shows and
  // enables both there (+0x14 / +0x18 1), hides and locks them elsewhere
  for (int id : {60, 61}) {
    if (page == 32) { view_->hidden.erase(id); view_->disabled.erase(id); }
    else { view_->hidden.insert(id); view_->disabled.insert(id); }
  }
  if (page != 32 && view_->focusInput == 60) view_->focusInput = 50;
  radioRefresh();
}

// FUN_004e8ad0 0x16 / 0x32 on page 0x20: button 61 (8,172,16) and enabled with a name in 60, else (150,150,150) locked
void FrontEnd::radioSearchEdited() {
  if (!view_) return;
  view_->textOverride[60] = radioSearch_;
  const auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  if (radioSearch_.empty()) { view_->textColor[61] = rgb(150, 150, 150); view_->disabled.insert(61); }
  else { view_->textColor[61] = rgb(8, 172, 16); view_->disabled.erase(61); }
}

// FUN_004e8ad0 0x1D 0x3D (and 0x25 on 0x3C): the name (FUN_00472b10) goes out as 0xB3 when online and not empty;
// 61 grey and locked until the field changes or the page is entered again; offline the answer "not found" (event 0x2A
// with 0) follows at once
void FrontEnd::radioSearchStart() {
  if (!view_) return;
  if (radioLink_.find && !radioSearch_.empty()) radioLink_.find(radioSearch_);
  view_->textColor[61] = uint16_t(((150 & 0xf8) << 8) | ((150 & 0xfc) << 3) | (150 >> 3));
  view_->disabled.insert(61);
  if (!radioLink_.find) radioSearchAnswer(0, false);
}

// FUN_004a9310 / FUN_004a9360 -> FUN_004e8ad0 case 0 event 0x2A (FUN_004a9360 first: -1 -> -2, busy -> -3)
void FrontEnd::radioSearchAnswer(int station, bool busy) {
  if (state_ != State::RadioScreen || !view_) return;
  if (busy) radioSearchState_ = -3;
  else if (station == 0 && radioSearchState_ == -1) radioSearchState_ = -2;
  const std::string name = radioSearch_;
  auto clearField = [&] {  // FUN_00561270(empty) on 60
    radioSearch_.clear();
    view_->textOverride[60] = "";
  };
  if (radioSearchState_ == 0) {
    if (station == 0) {  // Text 594 "Agent %s nicht gefunden" with the name ("%s", DAT_005d284c), DLG\G_OK
      std::string t = catalog_.text(594);
      if (const size_t p = t.find("%s"); p != std::string::npos) t.replace(p, 2, name);
      clearField();
      showOkBox(t);
    } else {  // "%s %s\n%s": name, 596 "nimmt gerade am Spiel teil.", 597 "Willst Du ihn ... einladen?"; OK / Cancel
      clearField();
      radioSearchState_ = station;
      showOkCancel(name + " " + catalog_.text(596) + "\n" + catalog_.text(597), [this](bool ok) {
        // 0x2E: DAT_00643320 >= 1 and OK (DAT_006200b0 == 1) -> FUN_004e4b00 (private chat with the station)
        if (ok && radioSearchState_ > 0) {
          radioInvite_ = radioSearchState_;
          if (radioLink_.invite) radioLink_.invite(radioInvite_);
        }
        radioSearchState_ = 0;
      });
    }
  } else if (radioSearchState_ == -2) {  // Text 21 "Keine Antwort"
    radioSearchState_ = 0;
    showOkBox(catalog_.text(21));
  } else if (radioSearchState_ == -3) {  // Text 20 "Deine Party ist nicht greifbar" (format without %s)
    radioSearchState_ = 0;
    clearField();
    showOkBox(catalog_.text(20));
  }
}

// FUN_004e7180 / FUN_004e6d10 / FUN_004e6820: memories, switch, head and list of the page
void FrontEnd::radioRefresh() {
  if (!view_ || state_ != State::RadioScreen || !radioLink_.radio) return;
  const Radio& r = *radioLink_.radio;
  auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  const std::string sep = " : ";  // DAT_005d21ec
  for (int k = 0; k < 4; ++k) {
    const int ch = r.slotChannel(k);
    if (k > 0 && 11 + k != radioMemEdit_) view_->textOverride[11 + k] = ch < 1000 ? std::to_string(ch) : std::string();
    std::string t;
    // A237: FUN_004e6d10 sets the colour (FUN_00560970) only for a message with a sender name; without one
    // (and without a message) the STATIC_TEXT keeps the colour it had (-1 = unchanged)
    int col = -1;
    if (radioJam() && ch != 3 && ch != 0) {
      t = catalog_.text(radioLink_.ownJammer ? 198 : 177);
      col = rgb(200, 0, 0);
    } else {
      const auto ms = r.messagesOf(ch);
      if (!ms.empty()) {  // the newest message, coloured by its sender (only with a name: person +0x10)
        const Radio::Message& m = *ms.back();
        t = (m.sender.empty() ? std::string() : m.sender + sep) + m.text;
        const Radio::Sender mk = r.kindOf(m);
        if (!m.sender.empty())
          col = mk == Radio::Sender::Friend ? rgb(0, 200, 200) : mk == Radio::Sender::Own ? rgb(200, 0, 0)
              : mk == Radio::Sender::System ? rgb(0, 200, 0) : rgb(200, 200, 200);
      }
      if (r.scrambled(ch, radioLink_.descrambler)) { t = catalog_.text(196); col = rgb(200, 0, 0); }
      if (ch >= 990 && ch <= 993 && ch - 990 + 1 == radioLink_.ownCity) { t = r.channelName(ch); col = rgb(0, 200, 0); }
    }
    view_->textOverride[1 + k] = t;
    if (col >= 0) view_->textColor[1 + k] = uint16_t(col);
    // FUN_004e6d10 end (FUN_00560a00): background (100,100,100) for the active memory (DAT_00603b4c) without a private
    // chat (DAT_00603724 == 0), otherwise (8,8,8) (A237)
    view_->textBg[1 + k] = k == r.currentSlot() && r.privateChannel() == 0 ? rgb(100, 100, 100) : rgb(8, 8, 8);
  }
  // FUN_004e7180: "Speichere Nachrichten" 43 with messages on the channel (FUN_004258b0) and not jammed (except 3 / 0),
  // otherwise the grey picture 53
  {
    const int cc = r.currentChannel();
    const bool canLog = !r.messagesOf(cc).empty() && (!radioJam() || cc == 3 || cc == 0);
    if (canLog) { view_->hidden.erase(43); view_->hidden.insert(53); }
    else { view_->hidden.insert(43); view_->hidden.erase(53); }
  }
  // FUN_004e7180 (asm 0x4e7765..0x4e77df): in a private chat (DAT_00603724) and not jammed (DAT_00603b64), in a city
  // (DAT_005dbd44) or on channel 3 / 0: 45 "Beende privaten Chat" and switch 80 state 4 (SWITCH05); otherwise the grey
  // 55 and state DAT_00603b4c (the active memory 0..3, SWITCH01..04 - the images in DLG order, FUN_0055cee0)
  {
    const int cc = r.currentChannel();
    const bool priv = r.privateChannel() != 0 && (!radioJam() || cc == 3 || cc == 0);
    if (priv) { view_->hidden.erase(45); view_->hidden.insert(55); }
    else { view_->hidden.insert(45); view_->hidden.erase(55); }
    view_->imageOverride[80] = "DLG\\CHAT\\SUB\\SWITCH0" + std::to_string((priv ? 4 : r.currentSlot()) + 1);
  }
  // Chat_UpdateInput FUN_004e8980: field 50 active only where sending is allowed (FUN_0041cc80 rules: not channel 0,
  // no news / foreign city channel, 783 only for pirates) and, when jammed, only on channel 3
  {
    const int cc = r.currentChannel();
    if (Radio::maySend(cc, r.ownCity()) && !(radioJam() && cc != 3)) {
      view_->disabled.erase(50);
      if (radioMemEdit_ < 0 && view_->focusInput != 60) view_->focusInput = 50;
    } else {
      view_->disabled.insert(50);
      if (radioMemEdit_ < 0 && view_->focusInput != 60) view_->focusInput = -1;
    }
    // "Buche Kanal" (asm 0x4e76e3): locked when jammed (except 3 / 0), from 1000 on or already booked; grey 54 then
    const Radio::Channel* rc = r.channel(cc);
    const bool locked = (radioJam() && cc != 3 && cc != 0) || cc >= 1000 || (rc && rc->listed);
    if (locked) { view_->hidden.insert(44); view_->hidden.erase(54); }
    else { view_->hidden.erase(44); view_->hidden.insert(54); }
  }
  const int ch = r.currentChannel();
  if (radioPage_ == 30) {  // FUN_004e6820: head "%i \"%s\"" / "\"%s\"", list "%s : %s" wrapped to width - 20
    view_->textOverride[33] = ch < 1000 ? std::to_string(ch) + " \"" + r.channelName(ch) + "\"" : "\"" + r.channelName(ch) + "\"";
    std::vector<std::string> rows;
    view_->lineColor[30].clear();
    const Widget* list = nullptr;
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == 30 && w.tag == 'i') list = &w;
    const Font* f = ui_.fontId(list && list->fontHeight ? list->fontHeight : 13);
    const int width = (list ? list->w : 418) - 20;
    auto wrapped = [&](const std::string& t) {  // FUN_00503510
      return f ? wrapRows(*f, t, width) : std::vector<std::string>{t};
    };
    if (radioJam() && ch != 3 && ch != 0) {
      view_->lineColor[30][0] = rgb(0, 200, 0);
      rows.push_back(catalog_.text(radioLink_.ownJammer ? 198 : 177));
    } else if (r.scrambled(ch, radioLink_.descrambler)) {
      view_->lineColor[30][0] = rgb(0, 200, 0);
      rows.push_back(catalog_.text(196));
    } else {
      for (const Radio::Message* m : r.messagesOf(ch)) {
        const Radio::Sender mk = r.kindOf(*m);
        const uint16_t col = mk == Radio::Sender::Friend ? rgb(0, 200, 200) : mk == Radio::Sender::Own ? rgb(200, 0, 0)
                           : mk == Radio::Sender::System ? rgb(0, 200, 0) : rgb(200, 200, 200);
        for (const std::string& s : wrapped(m->sender.empty() ? m->text : m->sender + sep + m->text)) {
          view_->lineColor[30][int(rows.size())] = col;
          rows.push_back(s);
        }
      }
    }
    const int vis = list && !list->fields.empty() ? std::max(1, list->fields[0]) : 18;
    // FUN_004e6820: the reading position is kept unless the scroller stood at its end (then to the end, FUN_00566400)
    const auto old = view_->linesOverride.find(30);
    const auto oldTop = view_->lineScroll.find(30);
    const int oldRows = old != view_->linesOverride.end() ? int(old->second.size()) : 0;
    const int top = oldTop != view_->lineScroll.end() ? oldTop->second : 0;
    view_->linesOverride[30] = rows;
    view_->lineScroll[30] = listRefreshTop(top, oldRows, int(rows.size()), vis);
    // A229: FUN_00564400 clears the selection (+0x88 = 0); at the end FUN_00566400(rows) selects the last row
    // (+0x88 = rows, its +0x24 set: drawn with swapped colours, Fnt_SelectedRow)
    if (top == std::max(0, oldRows - vis) && !rows.empty()) view_->lineHighlight[30] = int(rows.size()) - 1;
    else view_->lineHighlight.erase(30);
  } else if (radioPage_ == 31) {  // FUN_004e6530: booked channels 1..999, "Status Nummer Name"
    std::vector<std::string> rows;
    radioChannelRows_.clear();
    for (const Radio::Channel& c : r.channels()) {
      if (!c.listed || c.freq == 0 || c.freq >= 1000) continue;
      std::string status;  // the memories 1..3 holding the channel (0x603718..0x603724), as digits
      for (int k = 1; k < 4; ++k)
        if (r.slotChannel(k) == c.freq) status += std::to_string(k);
      rows.push_back(status + "\t" + std::to_string(c.freq) + "\t\"" + c.name + "\"");  // "%i" / "\"%s\"" (0x5d2084/88)
      radioChannelRows_.push_back(c.freq);
    }
    view_->linesOverride[31] = rows;
  } else {  // FUN_004e6160: persons but "Du" (0) and the own name (0xFFFE), with a name
    std::vector<std::string> rows;
    radioPersonRows_.clear();
    view_->lineColor[32].clear();
    for (const Radio::Person& p : r.persons()) {
      if (p.id == 0 || p.id == 0xFFFE || p.name.empty()) continue;
      // city +0x32: 0 -> text 144 "nicht ausgerichtet", else the city name; rank +0x31 by FUN_004c5210 (0x1D chars);
      // "F" friend (+0x3C bit 0), "J" ("G" in German, DAT_00639754 == 2) blocked (bit 1), else " " (0x5d1f88..90)
      const std::string city = p.city == 0 ? catalog_.text(144) : cityNameBySel(p.city);
      std::string rank = p.rank >= 0 && size_t(p.rank) < ranks_.size() ? ranks_[size_t(p.rank)].name : std::string();
      if (rank.size() > 0x1D) rank.resize(0x1D);
      const std::string fr = (p.flags & 1) ? "F" : " ";
      const std::string bl = (p.flags & 2) ? (vfs_.edition() == Edition::German ? "G" : "J") : " ";
      // a person without a message in the memories' channels is grey (150,150,150) (FUN_00563e80 flag 1)
      if (!r.hasMessage(p.id)) view_->lineColor[32][int(rows.size())] = rgb(150, 150, 150);
      rows.push_back(p.name + "\t" + city + "\t" + rank + "\t" + fr + "\t" + bl);
      radioPersonRows_.push_back(p.id);
    }
    view_->linesOverride[32] = rows;
  }
}

std::string FrontEnd::radioSaveLog() {
  if (!radioLink_.radio) return {};
  const Radio& r = *radioLink_.radio;
  const int ch = r.currentChannel();
  if (radioJam() && ch != 3 && ch != 0) return {};
  // "%s %d \"%s\"  %s %c,%i,%i  %d-%02d-%02d  %d:%02d:%02d\n" (0x5ab0b8): text 33 "Kanal", number, name, text 34
  // "Standort", map square, month-day-year % 100, time; then "%s : %s\n" (0x5ab0f0) per message and "\n"
  const std::time_t now = std::time(nullptr);
  const std::tm lt = localTime(now);
  const std::string& sq = radioLink_.square;
  char head[512];
  const int citySel = currentCitySel();
  if (radioLink_.inCity && citySel >= 1 && citySel <= 6) {
    // A54: docked in a city (+0x3CC != 0) "%s %d \"%s\"  %s: %s  %d-%02d-%02d  %d:%02d:%02d\n" (0x5ab088):
    // text 107 "Stadt" (DAT_0060e99c) and the city's name (+0x120) instead of the map square
    std::snprintf(head, sizeof head, "%s %d \"%s\"  %s: %s  %d-%02d-%02d  %d:%02d:%02d\n", catalog_.text(33).c_str(), ch,
                  r.channelName(ch).c_str(), catalog_.text(107).c_str(), cityNameBySel(citySel).c_str(), lt.tm_mon + 1,
                  lt.tm_mday, lt.tm_year % 100, lt.tm_hour, lt.tm_min, lt.tm_sec);
  } else {
    std::snprintf(head, sizeof head, "%s %d \"%s\"  %s %c,%i,%i  %d-%02d-%02d  %d:%02d:%02d\n", catalog_.text(33).c_str(),
                  ch, r.channelName(ch).c_str(), catalog_.text(34).c_str(), sq.size() > 0 ? sq[0] : 'A',
                  sq.size() > 1 ? sq[1] - '0' : 1, sq.size() > 2 ? sq[2] - '0' : 1, lt.tm_mon + 1, lt.tm_mday,
                  lt.tm_year % 100, lt.tm_hour, lt.tm_min, lt.tm_sec);
  }
  std::string out = head;
  for (const Radio::Message* m : r.messagesOf(ch)) out += m->sender + " : " + m->text + "\n";
  out += "\n";
  if (!saveDir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(saveDir.parent_path(), ec);
    if (FILE* fp = std::fopen((saveDir.parent_path() / "chat.log").string().c_str(), "at")) {
      std::fwrite(out.data(), 1, out.size(), fp);
      std::fclose(fp);
    }
  }
  return out;
}

// FUN_004e8ad0 event 0x25 on the fields 11..19: Esc restores the number; a number > 0 or "0" sets the memory
// (Radio_SetSlot) and makes it the active one (DAT_00603b4c = id - 11, switch 80), anything else restores the number
void FrontEnd::radioMemCommit(bool cancel) {
  if (radioMemEdit_ < 0 || !radioLink_.radio) { radioMemEdit_ = -1; return; }
  Radio& r = *radioLink_.radio;
  const int slot = radioMemEdit_ - 11;
  const std::string s = radioMemText_;
  radioMemEdit_ = -1;
  if (!cancel && !s.empty() && (std::atoi(s.c_str()) > 0 || s == "0")) {
    r.setSlot(slot, std::atoi(s.c_str()));
    r.setCurrent(slot);
  }
  radioRefresh();
}

// FUN_004e8580 (page "Kanäle", DAT_005c9b10 = menu line): 0..2 "Definiere als Kanal n" -> Radio_SetSlot(n + 1),
// 3 "Streiche Kanal" -> unbooked, dropped unless memory 1..3 holds it; 4 "Abbrechen" / -1 nothing
void FrontEnd::radioMenuChoice(int line) {
  if (!radioLink_.radio) return;
  Radio& r = *radioLink_.radio;
  if (radioMenuPerson_ >= 0) {  // page "Teilnehmer" (FUN_004e8580 0x20): greyed lines do nothing
    const int id = radioMenuPerson_;
    radioMenuPerson_ = -1;
    if (line >= 0 && !radioMenuGrey_.count(line)) {
      if (line == 0) r.toggleFriend(id);
      else if (line == 1) r.toggleBlocked(id);
      else if (line == 4) r.removePerson(id);  // FUN_0041c6e0
      else if (line == 2) {  // FUN_004e4b00 (AOL: FUN_004e51f0) for a person online (not saved) and not busy
        const Radio::Person* p = r.person(id);
        if (p && !p->saved && !p->busy && radioLink_.invite) radioLink_.invite(id);
      }
    }
    radioRefresh();
    if (line == 3 && !radioMenuGrey_.count(3)) openReport(id);  // 0x4e86f9: DAT_00603738 = person +0xC, FUN_004e5fa0
    return;
  }
  if (radioMenuFreq_ < 0) return;
  if (line >= 0 && line < 3) r.setSlot(line + 1, radioMenuFreq_);
  else if (line == 3) r.strike(radioMenuFreq_);
  radioMenuFreq_ = -1;
  radioRefresh();
}

// FUN_004e5fa0: CHAT_R_S.DLG at sea (DAT_005dbd44 == 0), CHAT_R_C.DLG in a city; FUN_004e5980 event 0xD: widget 10 =
// the channel header, list box 1 = the reported player's messages (FUN_004e5530), DAT_00642ee8 = -1.
// The dialog follows RadioLink::inCity (OpenSARAC opens the radio screen only at sea, so CHAT_R_S in play).
// FUN_004e5530 (asm 0x4e564e..0x4e56ba): every message is wrapped by FUN_00503510 (text + 1, list font +0x84, width
// +0x14 - 20) over as many rows as needed, all with the same item data (0x80000000 + entry index)
void FrontEnd::openReport(int station) {
  if (!radioLink_.radio) return;
  report_.open(*radioLink_.radio, station, playerName, catalog_.text(33));
  reportRow_ = -1;
  openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_R_C.DLG" : "DLG\\CHAT\\CHAT_R_S.DLG", kSubReport);
  if (!sub_) return;
  DialogView& v = sub_->view;
  v.textOverride[10] = report_.header();
  const Widget* list = nullptr;
  for (const Widget& w : v.dlg.widgets)
    if (w.id == 1 && w.tag == 'i') list = &w;
  const Font* f = ui_.fontId(list && list->fontHeight ? list->fontHeight : 13);
  const int width = (list ? list->w : 418) - 20;
  std::vector<std::string> rows;
  reportLines_.clear();
  for (size_t r = 0; r < report_.rows().size(); ++r) {
    std::vector<std::string> parts = f ? wrapRows(*f, report_.rowText(int(r)), width) : std::vector<std::string>{report_.rowText(int(r))};
    for (std::string& p : parts) {
      rows.push_back(std::move(p));
      reportLines_.push_back(int(r));
    }
  }
  v.linesOverride[1] = rows;
  v.textOverride[53] = "";
  v.focusInput = 53;
}

// FUN_004e5980 0x26: a click on the list row clicked before flips it (FUN_004e56d0), another row is remembered; 0x28
// (double click) flips at once. FUN_004e56d0 flips every row of that message (the run of rows with the same item data
// around DAT_00642ee8). Colours of FUN_005648f0: marked (200,0,0), unmarked (0,200,0)
void FrontEnd::reportRowClick(int line) {
  if (!sub_ || sub_->kind != kSubReport || line < 0 || size_t(line) >= reportLines_.size()) return;
  sub_->view.lineHighlight[1] = line;
  if (line != reportRow_) {
    reportRow_ = line;
    return;
  }
  const int row = reportLines_[size_t(line)];
  report_.toggle(row);
  const auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  for (size_t i = 0; i < reportLines_.size(); ++i)
    if (reportLines_[i] == row) sub_->view.lineColor[1][int(i)] = report_.marked(row) ? rgb(200, 0, 0) : rgb(0, 200, 0);
}

// FUN_004e5980 0x1D OK (DAT_0062009c = 2): online FUN_004e5810 (widget 10 + EDIT 53 + list 1) -> 0x93 / 0x94; in any
// case DAT_005c9b10 = 0x78 -> on closing FUN_004e8580 opens CHAT_RSS.DLG "Meldung wurde übertragen" (FUN_004e54a0)
void FrontEnd::reportOk() {
  const std::string subject = sub_ ? sub_->input : std::string();
  sub_.reset();
  if (radioLink_.report)
    if (auto o = report_.build(subject)) radioLink_.report(*o);
  // FUN_004e54a0: CHAT_RSS at sea, CHAT_RSC with DAT_005dbd44
  openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_RSC.DLG" : "DLG\\CHAT\\CHAT_RSS.DLG", kSubReportDone);
}

void FrontEnd::openScores(bool online, const std::array<int, 3>& own, const std::array<std::array<int, 3>, 4>& teams) {
  // FUN_00479e40: the own entry (name +0x3A0, rank of +0x3C4, +0x3D0 downed, +0x3D2 kills, +0x3D4 crashes)
  scoreList_.clear();
  scoreList_.push_back({playerName, rankFor(ranks_, player.points), own[0], own[1], own[2], player.points});
  scoreTeams_ = teams;
  // **approximation** A227: the original waits at sea for the count (FUN_00479f70) and opens the dialog with "Lade..."
  // until every 0x11 entry is in; OpenSARAC opens it at once and shows "Lade..." until the one answer (ScoreList)
  scoresPending_ = online;
  scoresRequest_ = online;
  enter(State::Scores);
}

void FrontEnd::scoresReceived(const std::vector<ScoreEntry>& others) {
  for (const ScoreEntry& e : others) scoreList_.insert(scoreList_.begin(), e);  // FUN_004c4c10 -> List_Prepend
  scoresPending_ = false;
  if (state_ == State::Scores) refreshScores();  // FUN_004c9d50 event 0x36
}

void FrontEnd::refreshScores() {
  if (!view_) return;
  // FUN_004c9d50 case 0xD / event 0x36: while entries are missing labels 100 "Lade..." and 101 (count) show, 1..10 not
  if (scoresPending_) {
    for (int id = 1; id <= 10; ++id) view_->hidden.insert(id);
    view_->hidden.erase(100);
    view_->hidden.erase(101);
    return;
  }
  view_->hidden.insert(100);
  view_->hidden.insert(101);
  for (int id = 1; id <= 10; ++id) view_->hidden.erase(id);
  std::vector<std::string> rows;
  // FUN_004ca1d0: name, rank name (FUN_004c5210), +0x12 kills, +0x10 downed, +0x14 crashes in the default colours
  for (const ScoreEntry& e : scoreList_) {
    const std::string rank = e.rank >= 0 && size_t(e.rank) < ranks_.size() ? ranks_[size_t(e.rank)].name : "";
    rows.push_back(e.name + "\t" + rank + "\t" + std::to_string(e.kills) + "\t" + std::to_string(e.downed) + "\t" +
                   std::to_string(e.crashes));
  }
  view_->lineColor[1].clear();
  if (mode == GameMode::TeamCombat) {  // FUN_004ca2a0: the four cities (+0x120, +0x174, +0x170, +0x178) in (0,200,0)
    for (int t = 0; t < 4; ++t) {
      view_->lineColor[1][int(rows.size())] = uint16_t(((200 & 0xfc) << 3));
      rows.push_back(cityNameBySel(t + 1) + "\t\t" + std::to_string(scoreTeams_[size_t(t)][0]) + "\t" +
                     std::to_string(scoreTeams_[size_t(t)][1]) + "\t" + std::to_string(scoreTeams_[size_t(t)][2]));
    }
  }
  view_->linesOverride[1] = rows;
}

std::vector<std::string> FrontEnd::debugScoreLines() const {
  if (!view_ || view_->hidden.count(1)) return {};
  auto it = view_->linesOverride.find(1);
  return it == view_->linesOverride.end() ? std::vector<std::string>{} : it->second;
}

void FrontEnd::onButton(int id) {
  switch (state_) {
    case State::RadioScreen:  // FUN_004e8ad0
      if (id == 46) { radioLeave(); break; }  // 0x1D 0x2E: DAT_0062009c = 0x2E, back to the sea / departments
      if (id == 61 && !view_->disabled.count(61)) { radioSearchStart(); break; }  // 0x1D 0x3D
      if (id == 60 && !radioLink_.combat) {  // EDIT 60 gets the focus (in combat +0x16C = 0: no input)
        if (radioMemEdit_ >= 0) radioMemCommit(true);
        view_->focusInput = 60;
        break;
      }
      if (id == 50 && !view_->disabled.count(50)) { view_->focusInput = 50; break; }
      if (id == 45 && !view_->hidden.count(45) && radioLink_.priv) {  // 0x1D 0x2D: FUN_0041eab0
        radioLink_.priv->leave(radioLink_.ownStation);
        radioPrivSeen_ = 0;
        radioRefresh();
        break;
      }
      if (id == 43) {  // 0x1D 0x2B (asm 0x4ea6f3): KEYDIAL, FUN_0041e700, FUN_004e60d0, FUN_004e8980
        radioSaveLog();
        // A54: FUN_004e60d0 opens CHAT_LOS.DLG at sea / CHAT_LOC.DLG with DAT_005dbd44 (the city's room),
        // "Chat-Nachrichten wurden gespeichert", handler FUN_004e6030
        openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_LOC.DLG" : "DLG\\CHAT\\CHAT_LOS.DLG", kSubLogDone);
        radioRefresh();
        break;
      }
      if (id == 44 && !view_->hidden.count(44) && radioLink_.radio) {  // 0x1D 0x2C: +0xC = 1, 44 off, grey 54 on
        radioLink_.radio->book();
        radioRefresh();
        break;
      }
      if (id >= 12 && id <= 14 && !view_->disabled.count(id)) {  // EDIT fields of the memory numbers
        if (radioMemEdit_ >= 0 && radioMemEdit_ != id) radioMemCommit(true);
        radioMemEdit_ = id;
        radioMemText_ = view_->textOverride[id];
        view_->focusInput = id;
        break;
      }
      if (id >= 37 && id <= 39 && !view_->disabled.count(id)) { radioPageSet(30 + id - 37); break; }  // 0x1A 0x25..0x27
      if (id >= 81 && id <= 84 && radioLink_.radio && id - 81 != radioLink_.radio->currentSlot()) {  // 0x1A 0x51..0x54
        radioLink_.radio->setCurrent(id - 81);
        radioRefresh();
      }
      break;
    case State::Scores:  // FUN_004c9d50 event 0x1D: the "Exit" list button closes -> FUN_00479f90 -> CODENAME
      if (id == 2) enter(State::CodeName);
      break;
    case State::NetEnter:  // after a failure any click returns to the login
      if (netFailed_) enter(State::CodeName);
      break;
    case State::NetLost:  // FUN_004c5bd0 0x1D: the "Exit" list closes (A308: back to the login)
      if (id == 2) enter(State::CodeName);
      break;
    case State::CodeName:  // State_CodeNameDone (0x476a70)
      if (id == 3) mode = GameMode::Full;
      else if (id == 4) mode = GameMode::FreeForAll;
      else if (id == 5) mode = GameMode::TeamCombat;
      else if (id == 11) { enter(State::Quit); return; }
      else return;
      enter(State::MainMenu);
      break;
    case State::MainMenu:  // State_MainMenuDone (0x476c80)
      if (id == 4) {  // "Spiel"
        if (!netAddress.empty()) enter(State::NetEnter);  // connect and log in first
        else startGame();
      }
      else if (id == 5) enter(State::CodeName);   // "Zurück"
      else if (id == 6) enter(State::Credits);    // "Credits"
      else if (id == 3) { optionsPage_ = 0; enter(State::Options); }  // "Optionen" (FUN_00479fe0)
      break;
    case State::Titles:
    case State::Briefing:
      if (id == 3 && page_ > 0) { --page_; showPage(pageFirst_, pageCount_); }
      else if (id == 4 && page_ < pageCount_ - 1) { ++page_; showPage(pageFirst_, pageCount_); }
      else if (id == 5) {
        if (state_ == State::Titles) enter(State::SelectCity);
        else enterCity(homeCity == 1 ? 3 : homeCity == 2 ? 0 : homeCity == 3 ? 1 : homeCity == 4 ? 2 : 0);  // new agent starts in the home city
      }
      break;
    case State::SelectCity:  // State_SelectCityDone (0x476db0)
      if (id >= 1 && id <= 4) { homeCity = id; view_->selected = id; }
      else if (id == 6) {
        // FUN_00476db0: start capital (n * 5 + 20) * 1000, n = cities 1..4 with more members (+0x164, from the server;
        // 0 in the single player -> 20000)
        int n = 0;
        for (int c = 1; c <= 4; ++c) n += homeCity >= 1 && homeCity <= 4 && cityMembers[homeCity] < cityMembers[c];
        player.credits = (n * 5 + 20) * 1000;
        cityJoins.push_back(homeCity);
        // FUN_00476db0: full game -> FUN_00476f20 (BREEFING), team combat -> FUN_0047a4d0 (CSARAC)
        enter(mode == GameMode::Full ? State::Briefing : mode == GameMode::TeamCombat ? State::CombatSarac : State::World);
      }
      break;
    case State::AskPay:  // FUN_00476f90
      if (id == 12) {
        const int sel = citySelId();
        if (sel >= 1 && sel <= 4) player.banned &= ~(1 << (sel - 1));  // FUN_004bfe90
        player.credits -= 10000;
        enterCity(currentCity);  // FUN_00471e40 again
      } else if (id == 13) {     // FUN_00472180: back to the sea
        leaveCityRequested = true;
        enterSea();
      }
      break;
    case State::AskJoin:  // FUN_00477010
      if (id == 12) {     // FUN_004bff00: +0x3CE = +0x3C1 = city (FUN_0041f830 / FUN_0051e7f0 refresh the boxes)
        homeCity = citySelId();
        player.lastHome = homeCity;
        cityJoins.push_back(homeCity);
      }
      if (id == 12 || id == 13) enterSelDep();
      break;
    case State::City:  // region ids -> departments (React0.cpp FUN_004c8a30)
      // event 0x1A (asm 0x4c963f..0x4c9684): an id of the region list DAT_005c9b24 is ignored when banned
      // (DAT_00642f20 == 3) and > 10, then whenever the price table is not valid (*DAT_00642824 == 0: online until
      // the server's 0x1F after City_DepartmentHandler 0xD cleared it) - leaving included (A245)
      if (cityRegionListed(id) && !economy().valid) break;
      // guard only: the capsule always ends in the home city (FUN_00534950), where enterCity opens the shipyard that
      // cannot be left without a purchase (FUN_0047a400, DAT_005c9b6c = 2; FUN_004ca3f0 event 0x14 -> 0, A105)
      if (id >= 1 && id <= 10 && player.capsule) {
        departmentDlg_ = kShipyardDialog;
        enter(State::Department);
      } else if (id >= 1 && id <= 10) {
        if (cityLocked_) { leaveCityRequested = true; save(); enterSea(); }  // no checks when banned
        else tryLeaveCity();
      } else if (cityLocked_ && id > 10 && id != 80) {  // FUN_004c8a30 0x1A: departments closed
      } else if (id >= 11 && id <= 20) { departmentDlg_ = shopDialog(); enter(State::Department); }    // Warenlager
      else if (id >= 21 && id <= 30) {  // Agententreff: FUN_004795e0 (+0x3CC != 0) -> Chat_Handler FUN_004e8ad0
        RadioLink l;
        if (cityRadio && cityRadio(l) && l.radio) {  // online (A54): the radio screen of the city
          l.inCity = true;
          openRadioScreen(l);
        } else {  // offline: the AgentMeet (A54)
          departmentDlg_ = kAgentsDialog;
          enter(State::Department);
        }
      }
      else if (id >= 31 && id <= 40) { departmentDlg_ = repairDialog(); enter(State::Department); }  // Trockendock
      else if (id >= 41 && id <= 50 && shipyardHere()) { departmentDlg_ = kShipyardDialog; enter(State::Department); }  // Werft
      else if (id == 80) {  // "Verlasse Spiel": FUN_004c8a30 event 0x1D -> text 85 "Bist Du sicher?" (Ja 30 / Nein 31)
        quitAsked_ = true;
        showQuestion(catalog_.text(85), [this](bool yes) {
          if (yes) { enter(State::MainMenu); return; }       // event 0x2E: DAT_006200b0 == 1 -> dialog ends, state 80
          leaveAsked_[0] = leaveAsked_[1] = leaveAsked_[2] = 0;  // FUN_004c87c0(EDX = 1): answer 2 resets the checks
        }, QuestionStyle{22, 100, 100});
      }
      break;
    case State::Options:
      if (optionsPage_ == 0) {  // FUN_004d0b10 -> FUN_0047a010
        if (id == 1 || id == 2 || id == 3) { optionsPage_ = id; enter(State::Options); }
        else if (id == 50) {
          if (optionsAtSea_) { optionsAtSea_ = false; enter(State::World); }  // FUN_0047a010 case 0x32, mode 0x1002
          else enter(State::MainMenu);
        }
      } else if (optionsPage_ == 1 && (id == 21 || id == 31 || id == 41)) {  // 0x1D: 0x15 / 0x1F / 0x29 Kalibrieren
        calibStart(id == 21 ? 1 : id == 31 ? 2 : 3);
      } else if (optionsPage_ == 1 && (id == 60 || id == 61)) {
        // 0x3C Ok: FUN_00427660 (periph.cfh) + FUN_004274b0 (sarac.cfh); 0x3D Abbrechen: FUN_00427570 +
        // FUN_00427390(1) (both read again); then the dialog end 0x15 clears what the device cannot serve
        if (id == 60) { saveJoyCalib(); saveOptions(); }
        else { loadJoyCalib(); joyOpts = joyBackup_; reloadSchemeName(); }
        applyJoyCaps();
        optionsPage_ = 0;
        enter(State::Options);
      } else if (optionsPage_ == 1 && id == 1) {  // "Setup" -> FUN_0047a200 -> SetupKeyboard (KEY_SET.DLG)
        optionsPage_ = 4;
        enter(State::Options);
      } else if (optionsPage_ == 4) {
        if (!keyCap_.active) keySetButton(id);
      } else if (id == 81 || id == 60) {  // Ok
        if (optionsPage_ == 2 || optionsPage_ == 3) saveOptions();
        if (optionsPage_ == 3 && onScreenSaved) onScreenSaved(graphics.screen);  // A316
        optionsPage_ = 0;
        enter(State::Options);
      } else if (id == 82 || id == 61) {  // Abbrechen
        if (optionsPage_ == 2) { audio = audioBackup_; applyAudio(); }
        if (optionsPage_ == 3) graphics = graphicsBackup_;
        optionsPage_ = 0;
        enter(State::Options);
      }
      break;
    case State::Navigation:
      if (nav.dormant) {
        if (id == 6) { dormantConfirmed = true; enter(State::World); }  // "Ok"
        else if (id == 11) enter(State::World);                         // "Abbrechen"
        else if (id == 2 || id == 4) {                                  // Autopilot / Kameras
          NavInfo n = nav;
          n.dormant = false;
          n.camera = id == 4;
          openNavigation(n);
        }
        break;
      }
      if (id == 5) {  // "Ruhemodus" (AUTOPILO / PHOTO): GO_DORM.DLG
        NavInfo n = nav;
        n.dormant = true;
        n.camera = n.teleport = false;
        openNavigation(n);
        break;
      }
      if (nav.camera) {
        if (id == 7 && selectedCamera >= 0) {  // "Betrachte": view from the camera
          cameraViewRequested = selectedCamera;
          enter(State::World);
        } else if (id == 9 && selectedCamera >= 0) {  // "Lösche"
          cameraDeleteRequested = selectedCamera;
          selectedCamera = -1;
        } else if (id == 32) {
          view_->focusInput = 32;
        } else if (id == 2) {  // "Autopilot": switch to the map screen
          NavInfo n = nav;
          n.camera = false;
          openNavigation(n);
        } else if (id == 11) {
          enter(State::World);
        }
        break;
      }
      if (id == 4) {  // AUTOPILO "Kameras" -> camera screen (mode 0x82)
        NavInfo n = nav;
        n.camera = true;
        n.newCamera = false;
        openNavigation(n);
        break;
      }
      if (nav.teleport && id == 6) {  // FUN_004db770 case 0x1D button 6 (asm 0x4dc1..0x4dc5)
        if (!nav.navSet) break;          // DAT_006432a0
        for (char c : navHeightText_)    // FUN_0057afb8: a non-digit (spaces allowed) -> OK box 613
          if (c != ' ' && !(c >= '0' && c <= '9')) { showOkBox(catalog_.text(613)); return; }
        const int h = std::atoi(navHeightText_.c_str());  // FUN_0057925b (atol)
        navHeightValue_ = h;
        if (h < 4) { openNavMsg(0x17, "4"); break; }  // "... kann nicht niedriger sein als 4"
        const float g = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
        const int maxH = int(((nav.sea - g) + 0x733c) / 100);
        if (maxH < h) { openNavMsg(0x1d, std::to_string(maxH)); break; }  // "... nicht größer sein als <max>"
        const float d = nav.sea + float(300 - h) * 100.0f - g;  // water depth 5000..390000 (DAT_005c718c)
        if (d > 390000.0f || d < 5000.0f) { openNavMsg(0x29, ""); break; }  // question: dangerous depth
        const int cost = teleportLine(h).cost;  // DAT_006431d8 from FUN_004d9390
        if (!player.debug && player.credits < cost) { openNavMsg(0x2f, ""); break; }  // "Du hast nicht genügend Credits"
        if (online) {  // priced by the server (A258)
          PurchaseOut o;
          o.kind = 5;
          o.level = h;
          o.x = int(nav.navX);
          o.z = int(nav.navZ);
          o.items = inv::itemsOf(player);
          o.ship = inv::shipOf(player);
          o.credits = player.credits;
          o.shipClass = player.shipClass;
          purchaseOut.push_back(std::move(o));
        }
        if (!player.debug) player.credits -= cost;  // FUN_004db770: not with +0x530
        if (cost > 0) addMoneyRecord("", catalog_.text(214), 0, 1, 0, cost);  // 0x4dc493: DAT_006432c4 (bss) = ""
        nav.height = h;
        teleportConfirmed = true;
        enter(State::World);
        break;
      }
      if (id == 6) {  // "Ok": checks, FUN_004c5830 (autopilot on)
        autopilotOk();
      } else if (id == 11) {
        enter(State::World);
      } else if (id == 8) {  // "Kameraliste An/Aus" (event 0x1C): no photos -> message 0x14, else the list view
        if (nav.cameras.empty()) openNavMsg(0x14, "");
        else setNavListView(true);
      } else if (id == 7 && navListView_ && selectedCamera >= 0) {  // "Betrachte" (FUN_00568620 -> FUN_004b3bd0)
        cameraViewRequested = selectedCamera;
        enter(State::World);
      } else if (id == 26) {
        view_->focusInput = 26;
      }
      break;
    case State::Refinery: {
      using S = RefineryScreens::Screen;
      if (id == 207 && refRemote_) {  // FUN_004777b0 (DAT_0062009c 1): DAT_005dbd40 &= ~0x20000002, back to the sea
        leaveOwnerHub();
      } else if (refRemote_ && refScreen_ == S::Hub && (id == 216 || id == 217)) {  // event 0x1C: cursor -/+ 1
        switchRemoteRefinery(refRemoteSel_ + (id == 216 ? -1 : 1));
      } else if (id == 207) {  // DLG\MANPL\EXIT: back to the sea (undock)
        leaveOwnerHub();
      } else if (refinery.own && refScreen_ == S::Hub && id == 665) {  // DAT_005d5890: sale to the home city
        if (refinery.sellable && homeCity >= 1 && homeCity <= 4) {
          char buf[160];  // "%s\n" 574 + 575 with the home city name (+0x120)
          std::snprintf(buf, sizeof buf, catalog_.text(575).c_str(), cityNameBySel(homeCity).c_str());
          showOkCancel(catalog_.text(574) + "\n" + buf, [this](bool yes) {
            if (!yes || !refinery.sellable) return;
            if (online) {  // FUN_00517ce0 -> 0x80 FUN_004ad4e0: the server decides (0x4E), then refinerySold
              refineryActions.push_back({refinery.index, 0, 0});
              refSalePending_ = refinery.index;
              refSalePrice_ = refinery.cityPrice;
              leaveRefineryRequested = !refRemote_;
              enter(State::World);
              return;
            }
            sellRefinery(refinery.index, refinery.cityPrice);
            refinery.own = false;
            refinery.sellable = false;
            save();
            leaveRefineryRequested = !refRemote_;  // not own any more: the owner screen closes (event 0x15, +0x54 != 1)
            enter(State::World);
          });
        }
      } else if (refinery.own && refScreen_ == S::Hub && id >= 170 && id <= 188) {
        // FUN_004faa50: 179+i -1 (not below -100), 185+i -10, 170+i +1 (not above 999), 175+i +10; FUN_00501120
        const int k = id >= 185 ? id - 185 : id >= 179 ? id - 179 : id >= 175 ? id - 175 : id - 170;
        const int step = id >= 185 ? -10 : id >= 179 ? -1 : id >= 175 ? 10 : 1;
        if (k < 4) {
          if (step == -1) { if (priceRegs_[k] > -100) --priceRegs_[k]; }
          else priceRegs_[k] = std::clamp(priceRegs_[k] + step, -100, 999);
          if (online)  // FUN_004acf00 (0x5D) from the hub
            regulatorsOut.push_back({refinery.index, {priceRegs_[0], priceRegs_[1], priceRegs_[2], priceRegs_[3]}});
          fillRefineryHub();
        }
      } else if (refinery.own && refScreen_ == S::Messages && (id == 704 || id == 778)) {  // EDIT 0x2C0 / 0x30A
        view_->focusInput = id;
        fillMailbox();
      } else if (refinery.own && refScreen_ == S::Messages && id == 779) {  // 0x30B "Benachrichtige SysOp"
        // FUN_005038f0 0x1D: marked lines (+0x150) -> FUN_00519650 + FUN_00519760 (0x97 with the subject of 0x30A,
        // 0x96 the lines), OK box 550; none marked -> 551
        if (mailMarked_.empty() || !online) {
          showOkBox(catalog_.text(551));
        } else {
          MailboxReport rep{refinery.index, mailSubject_, {}};
          for (size_t l : mailMarked_)
            if (l < mailbox_.size()) rep.times.push_back(mailbox_[l].time);
          mailboxReports.push_back(rep);
          mailSubject_.clear();
          mailMarked_.clear();
          showOkBox(catalog_.text(550));
        }
        fillMailbox();
      } else if (refinery.own && refScreen_ == S::Factory && online && id >= 681 && id <= 686 &&
                 !view_->hidden.count(id)) {  // FUN_004f6c90: price edits 681..686 (+0x128 + 4i)
        view_->focusInput = id;
        refUi_.priceEdit = id;
        refUi_.priceText.clear();
        refUi_.redraw(*view_);
      } else if (refinery.own && refScreen_ == S::Hub && id == 492 && !refAccWaitMs_) {  // EDIT 0x1EC
        view_->focusInput = 492;
        refAccText_.clear();
        fillRefineryHub();
      } else if (refinery.own && refScreen_ == S::Hub && id >= 189 && id <= 193) {
        repairUnit(id - 188);
      } else if (refinery.own && refScreen_ == S::Hub && id >= 194 && id <= 197) {
        repairTower(id - 194);
      } else if (refinery.own && refScreen_ == S::Hub && id >= 198 && id <= 201) {
        const std::string msg = callTransport(id - 197);
        view_->textOverride[490] = std::to_string(player.credits);
        if (!msg.empty()) {  // FUN_00552c10 refused: the original returns without a dialog
          view_->textOverride[775] = msg;  // status line under the hub ("Raffinerie arbeitet")
          view_->textOverride[776] = "";
        }
      } else if (refinery.own && (id == 208 || id == 210 || id == 211 || id == 212 || id == 214 || id == 215)) {
        // FUN_004faa50 & co.: DAT_0062009c 7 hub, 4 messages, 3 raw goods, 6 storage (only with produced
        // pieces, else text 339 "Fabrik ist leer"), 5 factory, 8 map
        const S next = id == 208 ? S::Hub : id == 210 ? S::Messages : id == 211 ? S::Raw
                     : id == 212 ? S::Storage : id == 214 ? S::Factory : S::Map;
        if (next == S::Storage && player.refinery(refinery.index).eco.produced.empty()) {
          refUi_.message = catalog_.text(339);
          view_->textOverride[304] = refUi_.message;
        } else {
          openRefineryScreen(next);
        }
      }
      break;
    }
    case State::Department: {
      // Exit buttons are not yet identified per dialog; any text button labelled like an exit returns.
      for (const Widget& w : view_->dlg.widgets)
        if (w.id == id && !w.texts.empty()) {
          const std::string& t = w.texts[0];
          std::string up = t;
          for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
          if (up.size() >= 4 && up.compare(up.size() - 4, 4, "EXIT") == 0) { leaveDepartment(); return; }  // image button ...\EXIT
          if (t == "Ok" || t == "OK" || t.rfind("Zur", 0) == 0 || t.rfind("Verlass", 0) == 0 || t == "Exit" || t == "Abbrechen") {
            leaveDepartment();
            return;
          }
        }
      break;
    }
    default: break;
  }
}

void FrontEnd::pollMessages() {
  // a module message opens the OK box once (the original shows them with FUN_004357a0) and is consumed.
  // "SARAC wurde gekauft" (393) is only a log entry in the original (FUN_004c3430): no box.
  auto take = [&](std::string& m) {
    if (!m.empty()) { okBox_ = m; m.clear(); }
  };
  if (shopActive_) take(shop_.message);
  if (dockActive_) take(dock_.message);
  if (yardActive_ && yard_.message != catalog_.text(393)) take(yard_.message);
  if (state_ == State::Refinery) take(refUi_.message);
}

void FrontEnd::click(int x, int y, bool shift) {
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  mx_ = x;
  my_ = y;
  if (calib_.kind != 0) return;
  if (sp_.active) return;  // A309: the prompt takes only keys
  if (state_ == State::CodeName && !sub_ && y >= kServerLineY && y < kServerLineY + kServerLineH) {  // A309: the line
    openServerPrompt();
    return;
  }
  if (subClick(x, y)) return;
  if (keyCap_.active) { keySetCaptured(true); return; }  // FUN_0048fb90: a mouse button cancels the capture
  if (!navMsg_ && !licence_ && scrollPress(x, y)) { scrollRelease(x, y); return; }  // press + release
  if (optionsClick(x, y)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (navMsg_ && okBox_.empty()) {  // var_dlg is modal: only its buttons 6 / 11 react (event 0x1D)
    const int id = ui_.hitTest(navMsg_->view, x, y);
    if (id == 6 || id == 11) {
      if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);  // FUN_00459cb0
      closeNavMsg(id);
    }
    return;
  }
  if (!okBox_.empty()) {  // modal: only its buttons react
    const BoxLayout b = boxLayout();
    for (int i = 0; i < b.buttons; ++i)
      if (x >= b.bx[i] && x < b.bx[i] + b.bw[i] && y >= b.by && y < b.by + b.bh) {
        if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
        if (question_) answerQuestion(i == 0);  // Ja / OK = true, Nein / Abbrechen = false
        else okBox_.clear();
      }
    return;
  }
  if (licence_) {  // modal sub dialog (handler 0x4f64f0): only its widgets react
    const int id = ui_.hitTest(*licence_, x, y);
    if (id >= 0) {
      if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);  // FUN_00459cb0(0x16)
      licenceClick(id);
    }
    return;
  }
  // TELEPORT / AUTOPILO field 26 loses the focus by a click elsewhere: end of editing with key 0 (event 0x19 -> 0x25)
  if (state_ == State::Navigation && !nav.camera && !nav.dormant && view_ && view_->focusInput == 26 &&
      ui_.hitTest(*view_, x, y) != 26) {
    view_->focusInput = -1;
    commitNavHeight(0);
  }
  struct Poll { FrontEnd& f; ~Poll() { f.pollMessages(); } } poll{*this};
  if (state_ == State::Refinery && refinery.own && refScreen_ == RefineryScreens::Screen::Hub && view_ &&
      homeCity >= 1 && homeCity <= 4)  // FUN_00519920: check box 511 only for citizens
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'k' && w.id == 511 && x >= w.x && x < w.x + 16 && y >= w.y && y < w.y + 16) {
        bool& on = player.refinery(refinery.index).autoTransport;
        on = !on;  // events 0x2B / 0x2C (FUN_004ad4b0 sends it to the server)
        if (online) refineryActions.push_back({refinery.index, 1, on ? 1 : 0});
        if (on) {  // 584 "%ld" price (FUN_00552d00(home)) + "\n" 585 + "\n" 586
          char buf[160];
          std::snprintf(buf, sizeof buf, catalog_.text(584).c_str(), long(transportPrice(homeCity, homeCity)));
          showOkBox(std::string(buf) + "\n" + catalog_.text(585) + "\n" + catalog_.text(586));
        }
        if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
        return;
      }
  pressMask_ = (state_ == State::Department && view_) ? ui_.maskAt(*view_, x, y) : 0;
  if (state_ == State::Intro) { enter(State::CodeName); return; }
  if (state_ == State::Credits) { enter(State::MainMenu); return; }
  if (!view_) return;
  const int id = ui_.hitTest(*view_, x, y);
  if (state_ == State::Refinery && refRemote_ && refScreen_ == RefineryScreens::Screen::Hub) {  // list 660 (event 0x26)
    if (const int l = ui_.textBoxLineAt(*view_, 660, x, y); l >= 0 && l < int(refRemoteList_.size())) {
      switchRemoteRefinery(l);
      return;
    }
  }
  if (state_ == State::Refinery && refinery.own && refScreen_ == RefineryScreens::Screen::Messages) {  // 501 0x26 / 0x28
    if (const int l = ui_.textBoxLineAt(*view_, 501, x, y); l >= 0 && l < int(mailbox_.size())) {
      if (!mailMarked_.erase(size_t(l))) mailMarked_.insert(size_t(l));
      fillMailbox();
      return;
    }
  }
  if (state_ == State::Navigation) {  // photo list: select a camera (map screens: its position = navigation point)
    const int list = nav.camera ? 21 : nav.teleport ? 34 : 35;
    if (const int l = ui_.textBoxLineAt(*view_, list, x, y); l >= 0 && l < int(nav.cameras.size())) {
      selectedCamera = l;
      view_->lineHighlight[list] = l;
      if (!nav.camera) {
        // FUN_004d97d0 / FUN_004db770 event 0x26: navigation point = camera x / z, height = (camera y - ground) / 100 m
        const Player::Camera& cm = nav.cameras[size_t(l)];
        nav.navX = cm.x;
        nav.navZ = cm.z;
        nav.navSet = true;
        if (nav.ground) navHeightValue_ = int((cm.y - nav.ground(cm.x, cm.z)) / 100.0f);
        if (nav.teleport) {
          navHeightText_ = std::to_string(navHeightValue_);
          view_->textOverride[26] = navHeightText_;
          refreshTeleportInfo();
        } else {
          // AUTOPILO (asm 0x4dae2a): DAT_00643298 = 1, DAT_006432b8 = chosen line (1-based); the hidden input 26
          // keeps its text ("Ok" parses it), the height shows in line 29
          navNewPoint_ = true;
          navPhotoIdx_ = l + 1;
          refreshAutopilotInfo();
        }
      }
      return;
    }
  }
  if (state_ == State::Navigation && !nav.camera && (id < 0 || id == 97) && x >= 0 && x < 450 && y >= 15 && y < 465) {  // click on the map
    mapToWorld(x, y - 15, nav.navX, nav.navZ);
    nav.navSet = true;
    if (nav.teleport) {
      refreshTeleportInfo();
    } else {  // FUN_004d97d0 case 0x1A: DAT_00643298 = 1, lines refreshed, the list view closes (FUN_004daf70(0))
      navNewPoint_ = true;
      if (navListView_) setNavListView(false);
      else refreshAutopilotInfo();
    }
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  const std::vector<RefineryOrder> queueBefore =
      state_ == State::Refinery && refinery.own ? player.refinery(refinery.index).eco.queue : std::vector<RefineryOrder>{};
  if (state_ == State::Refinery && refUi_.click(ui_, *view_, x, y, id, shift)) {
    bool produced = false;
    for (auto& op : refUi_.goodsOps) {
      produced = produced || op.op == 4;
      goodsOut.push_back({refinery.index, std::move(op)});
    }
    refUi_.goodsOps.clear();
    // factory edits (FUN_004f6c90 -> 0x82 FUN_004ad530 with the whole queue); producing changes it on both sides
    if (online && refinery.own && !produced && player.refinery(refinery.index).eco.queue != queueBefore)
      queueOut.push_back({refinery.index, player.refinery(refinery.index).eco.queue});
    if (refUi_.autoProductionOut >= 0) {  // 0x89 FUN_004ad820
      if (online && refinery.own) refineryActions.push_back({refinery.index, 2, refUi_.autoProductionOut});
      refUi_.autoProductionOut = -1;
    }
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (state_ == State::Department && shopActive_ && id == 244) {  // FUN_004f1320: "Schalte zum Finanz-Dialog"
    departmentDlg_ = kMoneyDialog;
    enter(State::Department);
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (state_ == State::Department && moneyPage() && moneyClick(id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (state_ == State::Department && shopActive_ && shop_.click(ui_, *view_, x, y, id, shift)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (state_ == State::Department && meetActive_ && meet_.click(*view_, id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  // the state before a purchase (dock / shipyard) for the server
  auto before = [&](int kind, int slot, int level) {
    PurchaseOut o;
    o.kind = kind;
    o.city = citySelId();
    o.slot = slot;
    o.level = level;
    o.items = inv::itemsOf(beforePlayer_);
    o.ship = inv::shipOf(beforePlayer_);
    o.credits = beforePlayer_.credits;
    o.shipClass = beforePlayer_.shipClass;
    return o;
  };
  if (online && (yardActive_ || dockActive_)) beforePlayer_ = player;
  yard_.bought.clear();
  dock_.done.clear();
  if ((state_ == State::Department || state_ == State::CombatSarac) && yardActive_ && yard_.click(ui_, *view_, x, y, id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    if (online && state_ == State::Department)
      for (int c : yard_.bought) purchaseOut.push_back(before(4, -1, c));
    if (state_ == State::CombatSarac && yard_.chosen()) combatToSea();
    return;
  }
  if (state_ == State::Department && dockActive_ && id == 998 && citySelId() > 0) {  // FUN_004f4e30 0x4f54a4
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    openLicence();
    return;
  }
  if (state_ == State::Department && tradeScreen_ && tradeClick(id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    return;
  }
  if (state_ == State::Department && seaCargo_ && id == 240) {  // "Zurück" (DAT_005d32e0): return 0
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    leaveSeaCargo();
    return;
  }
  if (state_ == State::Department && seaCargo_ && id == 244 && departmentDlg_ != kGMoneyDialog) {  // DAT_0062009c 2
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    dock_.sea = false;
    departmentDlg_ = kGMoneyDialog;
    enter(State::Department);
    return;
  }
  if (state_ == State::Department && seaCargo_ && departmentDlg_ != kGMoneyDialog && dock_.seaButton(*view_, id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);  // FUN_00459cb0
    pollMessages();
    return;
  }
  if (state_ == State::Department && dockActive_ && dock_.click(ui_, *view_, x, y, id)) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    if (online && !dock_.sea)
      for (const DryDock::Done& d : dock_.done) purchaseOut.push_back(before(d.act, d.slot, d.level));
    if (tradeScreen_ && tradeLink_.trade) {  // 0x1B on a cargo field: held + 0x2F, else withdrawn (0x31)
      const int a = dock_.selectedAnchor();
      if (a >= 0 && a != tradeLink_.trade->heldBay()) tradeLink_.trade->offerItem(player, a);
      else if (a < 0 && tradeLink_.trade->heldBay() >= 0) tradeLink_.trade->withdraw();
      tradeRefresh();
    }
    return;
  }
  if (id >= 0) {
    if (mixer_) mixer_->play(Sfx::KeyDial, 0.6f);  // UI click: FUN_00459cb0(22) = KEYDIAL from the handlers
    view_->pressed = id;  // drawn pressed until the mouse button is released (a new dialog starts unpressed)
    onButton(id);
  }
}

void FrontEnd::doubleClick(int x, int y) {  // Windows double click = event 8 instead of the second press
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  if (sub_ && sub_->kind == kSubRadioMenu) {
    // FUN_004e3c80 case 0x28 (asm 0x4e3ed4..0x4e3f7f): the row under the mouse; a row with the grey flag +0x14
    // (FUN_005648d0; FUN_005643a0(row, 1, text, 1, 0) for the bits of DAT_00642ee8) keeps the menu open, otherwise
    // DAT_005c9b10 = row and the menu ends (returns 0)
    const int line = ui_.textBoxLineAt(sub_->view, 1, x, y);
    if (line >= 0 && !radioMenuGrey_.count(line)) closeSub(line);
    return;
  }
  if (state_ == State::Options && optionsPage_ == 4 && view_ && !sub_ && okBox_.empty() && !comboOpen_ &&
      !keyCap_.active && ui_.listClick(*view_, 1, x, y)) {
    keySetDoubleClick();  // LIST_BOX 0x28 -> FUN_00462fb0 case 1
    return;
  }
  const int lid = radioPage_;
  if (state_ == State::RadioScreen && (lid == 31 || lid == 32) && view_ && !sub_ && okBox_.empty() &&
      ui_.listClick(*view_, lid, x, y)) {
    // LIST_BOX 0x28 -> FUN_004e81f0: CHAT_CHM.DLG / CHAT_PLM.DLG at the mouse (FUN_004e40f0 keeps it in the list)
    const int row = view_->lineHighlight[lid];
    const std::vector<int>& ids = lid == 31 ? radioChannelRows_ : radioPersonRows_;
    if (row >= 0 && size_t(row) < ids.size() && radioLink_.radio) {
      radioMenuFreq_ = lid == 31 ? ids[size_t(row)] : -1;
      radioMenuPerson_ = lid == 32 ? ids[size_t(row)] : -1;
      radioMenuGrey_.clear();
      if (lid == 32) {  // FUN_004e81f0 flags DAT_00642ee8
        const Radio& r = *radioLink_.radio;
        const Radio::Person* p = r.person(radioMenuPerson_);
        const int ch = r.currentChannel();
        if (radioJam()) { radioMenuGrey_.insert(2); radioMenuGrey_.insert(3); }       // | 0xC
        if (!p || p->busy || radioLink_.combat) radioMenuGrey_.insert(2);                  // | 4 (+0x38, combat)
        if (!p || p->flags) radioMenuGrey_.insert(4);                                      // | 0x10 (+0x3C)
        bool spoke = false;  // a message of him on the current channel, readable there
        for (const Radio::Message* m : r.messagesOf(ch)) spoke = spoke || m->senderId == radioMenuPerson_;
        if (ch == 0 || r.scrambled(ch, radioLink_.descrambler)) spoke = false;
        if (!spoke) radioMenuGrey_.insert(3);                                              // | 8
      }
      openSub(lid == 31 ? "DLG\\CHAT\\CHAT_CHM.DLG" : "DLG\\CHAT\\CHAT_PLM.DLG", kSubRadioMenu);
      if (sub_) {
        for (int g : radioMenuGrey_) sub_->view.lineColor[1][g] = uint16_t(((150 & 0xf8) << 8) | ((150 & 0xfc) << 3) | (150 >> 3));  // FUN_005648f0
        int lx = 30, ly = 175, lw = 418;
        for (const Widget& w : view_->dlg.widgets)
          if (w.id == lid && w.tag == 'i') { lx = view_->dlg.x + w.x; ly = view_->dlg.y + w.y; lw = w.w; }
        const Font* lf = ui_.fontId(1);
        const int lh = ui_.textBoxRows(*view_, lid) * ((lf ? lf->height : 13) + 1) + 1;  // rows + gaps (+0x80 = 1)
        DialogView& sv = sub_->view;
        sv.dlg.x = std::min(x, lx + lw - sv.dlg.w);
        sv.dlg.y = std::min(y, ly + lh - sv.dlg.h);
      }
    }
    return;
  }
  pressAt(x, y);
}

void FrontEnd::mouseMove(int x, int y) {
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  mx_ = x;
  my_ = y;
  if (comboDrag_) comboDragMove(y);
  if (scroll_.id && scroll_.part == Ui::ScrollBar::Thumb && view_)  // event 7 while dragging: follow the mouse
    if (const auto sb = ui_.scrollBar(*view_, scroll_.id)) Ui::setScrollValue(*view_, *sb, sb->valueAt(y));
}

bool FrontEnd::scrollPress(int x, int y) {
  DialogView* sv = scrollView();
  if (!sv || !okBox_.empty()) return false;
  for (const int id : ui_.scrollBarIds(*sv)) {
    const auto sb = ui_.scrollBar(*sv, id);
    if (!sb) continue;
    const auto part = sb->partAt(x, y);
    if (part == Ui::ScrollBar::None) continue;
    scroll_ = {id, part, sb->val, now_ + uint32_t(sb->periodMs)};  // FUN_0055c070: the press restarts the timer
    sv->scrollPressedId = id;
    sv->scrollPressedPart = part;
    if (part == Ui::ScrollBar::Up) Ui::setScrollValue(*sv, *sb, sb->val - sb->step);  // 0x1C at once
    if (part == Ui::ScrollBar::Down) Ui::setScrollValue(*sv, *sb, sb->val + sb->step);
    return true;
  }
  return false;
}

void FrontEnd::scrollTick() {  // timer event 0x17 of the held part
  DialogView* sv = scrollView();
  if (!scroll_.id || !sv) return;
  const auto sb = ui_.scrollBar(*sv, scroll_.id);
  if (!sb || sb->periodMs <= 0 || now_ < scroll_.next) return;
  scroll_.next = now_ + uint32_t(sb->periodMs);
  const int target = sb->valueAt(my_), pageStep = sb->page * sb->step;
  switch (scroll_.part) {
    case Ui::ScrollBar::Up: Ui::setScrollValue(*sv, *sb, sb->val - sb->step); break;
    case Ui::ScrollBar::Down: Ui::setScrollValue(*sv, *sb, sb->val + sb->step); break;
    case Ui::ScrollBar::Above:  // 0x1A on -4: page towards the mouse, not past it
      if (target < sb->val) Ui::setScrollValue(*sv, *sb, std::max(target, sb->val - pageStep));
      break;
    case Ui::ScrollBar::Below:  // 0x1A on -5
      if (sb->val < target) Ui::setScrollValue(*sv, *sb, std::min(target, sb->val + pageStep));
      break;
    default: break;
  }
}

void FrontEnd::scrollRelease(int x, int y) {
  DialogView* sv = scrollView();
  if (scroll_.id && sv && scroll_.part == Ui::ScrollBar::Thumb)
    if (const auto sb = ui_.scrollBar(*sv, scroll_.id)) {
      // FUN_0055f990: over the thumb its 0x1B takes the mouse position and ends the drag; a track only clears its
      // pressed flag (+0x34) and the drag (+0x78) goes on. Every button release then reaches every element as
      // (2, 0, x, y) (FUN_0055c0d0 broadcast): a drag still on ends there - over the arrows (FUN_0055bfb0(-1) /
      // (-2)) minimum / maximum, anywhere else (tracks, outside) the value from before the drag (+0x60)
      switch (sb->partAt(x, y)) {
        case Ui::ScrollBar::Thumb: Ui::setScrollValue(*sv, *sb, sb->valueAt(y)); break;
        case Ui::ScrollBar::Up: Ui::setScrollValue(*sv, *sb, sb->lo); break;
        case Ui::ScrollBar::Down: Ui::setScrollValue(*sv, *sb, sb->hi); break;
        default: Ui::setScrollValue(*sv, *sb, scroll_.oldVal); break;
      }
    }
  if (sv) sv->scrollPressedId = sv->scrollPressedPart = 0;
  scroll_ = {};
}

void FrontEnd::pressAt(int x, int y, bool shift) {
  deferredButton_ = -1;
  boxPressed_ = -1;
  if (calib_.kind != 0) return;
  if (keyCap_.active) { keySetCaptured(true); return; }  // FUN_0048fb90: a mouse button cancels the capture
  if (sub_ && sub_->kind == kSubHelp && scrollPress(x, y)) return;
  if (sub_) {  // text buttons of the sub dialog: pressed while held, fire on the release over themselves
    sub_->pressed = ui_.hitTest(sub_->view, x, y);
    sub_->view.pressed = sub_->pressed;
    return;
  }
  if (navMsg_ && okBox_.empty()) {  // var_dlg image buttons: fire on the release over the same button
    navMsgPressed_ = ui_.hitTest(navMsg_->view, x, y);
    navMsg_->view.pressed = navMsgPressed_;
    return;
  }
  if (!okBox_.empty()) {  // box buttons: pressed while held, fire on the release (0x1D)
    const BoxLayout b = boxLayout();
    for (int i = 0; i < b.buttons; ++i)
      if (x >= b.bx[i] && x < b.bx[i] + b.bw[i] && y >= b.by && y < b.by + b.bh) boxPressed_ = i;
    return;
  }
  if (licence_) { click(x, y, shift); return; }
  if (scrollPress(x, y)) return;
  if (view_ && okBox_.empty()) {
    const int id = ui_.hitTest(*view_, x, y);
    // text buttons (FUN_0055df40) and image buttons (FUN_0055cf80: press -> 0x1C, release inside -> 0x1D) fire on
    // the release over the same button and are drawn pressed meanwhile
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == id && (w.tag == 'd' || ((w.tag == 'b' || w.tag == 'c') && !w.texts.empty())) &&
          !view_->hidden.count(id)) {
        deferredButton_ = id;
        deferredShift_ = shift;
        view_->pressed = id;  // drawn pressed (+0x34)
        return;
      }
  }
  click(x, y, shift);
}

void FrontEnd::release(int x, int y) {
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  if (scroll_.id) { scrollRelease(x, y); return; }
  if (comboDrag_) { comboDragRelease(x, y); return; }
  if (sub_) {
    const int id = sub_->pressed;
    sub_->pressed = -1;
    sub_->view.pressed = -1;
    if (id > 0 && ui_.hitTest(sub_->view, x, y) == id) click(x, y);
    return;
  }
  if (navMsg_ && navMsgPressed_ >= 0) {
    const int id = navMsgPressed_;
    navMsgPressed_ = -1;
    navMsg_->view.pressed = -1;
    if (ui_.hitTest(navMsg_->view, x, y) == id) click(x, y);
    return;
  }
  if (boxPressed_ >= 0) {
    const int i = boxPressed_;
    boxPressed_ = -1;
    if (!okBox_.empty()) {
      const BoxLayout b = boxLayout();
      if (i < b.buttons && x >= b.bx[i] && x < b.bx[i] + b.bw[i] && y >= b.by && y < b.by + b.bh) click(x, y);
    }
    return;
  }
  if (deferredButton_ >= 0) {  // FUN_0055df40 event 2: fires only when still over the same button
    const int id = deferredButton_;
    deferredButton_ = -1;
    if (view_) view_->pressed = -1;
    if (view_ && ui_.hitTest(*view_, x, y) == id) click(x, y, deferredShift_);
    if (view_) view_->pressed = -1;
    return;
  }
  if (view_) view_->pressed = -1;
  if (state_ != State::Department || !view_ || pressMask_ <= 0 || !okBox_.empty()) return;
  const int src = pressMask_, dst = ui_.maskAt(*view_, x, y);
  pressMask_ = 0;
  if (dst <= 0 || dst == src) return;
  bool done = false;
  if (shopActive_) done = shop_.drop(*view_, src, dst);
  else if (dockActive_) done = dock_.drop(*view_, src, dst);
  if (done && mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
  pollMessages();
}

void FrontEnd::key(int k) {
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  if (calib_.kind != 0) { calibKey(k); return; }  // the calibration screen has the frame handler (DAT_0063514c)
  if (sp_.active || (state_ == State::CodeName && k == kKeyF2 && !sub_)) {  // A309
    serverKey(k);
    return;
  }
  if (sub_) {  // FUN_00434760: Esc ends the sub dialog; NEW_KEY: Return with a name -> result 1 (FUN_00462d60)
    if (sub_->kind == kSubHelp && k == kKeyReturn) { closeSub(0); return; }  // FUN_004cc140 event 0x16, key 0xD
    if (sub_->kind == kSubPrivInvite) {  // FUN_004e4c10 0x16: Y / y / 0x84 / 0xA4 / Return -> 2, N / n.. -> 3; Esc 3
      const bool yes = k == kKeyReturn || k == 'y', no = k == kKeyEscape || k == 'n';
      if (yes || no) {
        endSub();
        if (radioLink_.priv) radioLink_.priv->answer(yes);
      }
      return;
    }
    if (sub_->kind == kSubPrivLeft) {  // FUN_004e41c0 0x16: Return ends it; Esc ends any dialog (FUN_00434760)
      if (k == kKeyReturn || k == kKeyEscape) endSub();
      return;
    }
    if (sub_->kind == kSubPrivWait) {  // OK (shown with a result) by Return / Esc
      if ((k == kKeyReturn || k == kKeyEscape) && !sub_->view.hidden.count(3)) {
        endSub();
        if (radioLink_.priv) radioLink_.priv->closeWait();
      }
      return;
    }
    if (sub_->kind == kSubReport) {  // Esc: 0x14 -> DAT_0062009c = 3; EDIT 53 takes Backspace
      if (k == kKeyEscape) endSub();
      else if (k == kKeyBackspace && !sub_->input.empty()) {
        sub_->input.pop_back();
        sub_->view.textOverride[53] = sub_->input;
      }
      return;
    }
    if (sub_->kind == kSubReportDone) {
      if (k == kKeyReturn || k == kKeyEscape) endSub();
      return;
    }
    if (sub_->kind == kSubLogDone) {  // FUN_004e6030 0x16 (jump table 0x4e60a8): Return (0xD) ends it, any other key
      // KEYDIAL and the end (0x4e6057); Esc ends any dialog (FUN_00434760)
      if (k != kKeyReturn && k != kKeyEscape && mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
      endSub();
      return;
    }
    if (sub_->kind == kSubRadioMenu) {  // FUN_004e3c80: 0x16 Return -> row +0x88 - 1; Esc (0x15) -> -1
      const auto hl = sub_->view.lineHighlight.find(1);
      // asm 0x4e3f82: Return takes the marked row (+0x88 - 1) without the grey test; FUN_004e8580 ignores grey rows
      if (k == kKeyReturn && hl != sub_->view.lineHighlight.end()) closeSub(hl->second);
      else if (k == kKeyEscape) closeSub(-1);
      return;
    }
    if (k == kKeyEscape) {
      if (sub_->kind == 1) sub_->input.clear();
      closeSub(0);
    } else if (sub_->kind == 1) {
      if (k == kKeyBackspace && !sub_->input.empty()) sub_->input.pop_back();
      if (k == kKeyReturn && !sub_->input.empty()) { closeSub(1); return; }
      sub_->view.textOverride[1] = sub_->input;
    }
    return;
  }
  if (keyCap_.active) return;  // the platform hands keys to captureKey / captureKeyUp
  if (navMsg_) {  // FUN_00434760: Esc -> handler returns 1 -> the dialog ends without a button id
    if (k == kKeyEscape) closeNavMsg(0);
    return;
  }
  if (questionOpen()) {
    if (k == kKeyReturn || k == kKeyEscape) answerQuestion(k == kKeyReturn);
    return;
  }
  if (!okBox_.empty()) {
    if (k == kKeyReturn || k == kKeyEscape) okBox_.clear();
    return;
  }
  if (licence_) {  // FUN_00434760: Esc ends the sub dialog
    if (k == kKeyEscape) licenceClick(998);
    return;
  }
  if (state_ == State::Intro) { enter(State::CodeName); return; }
  if (pw_.active) {  // A303
    if (k == kKeyEscape) enter(State::CodeName);
    else if (k == kKeyReturn) passwordEntered();
    else if (k == kKeyF3 && !pw_.newAccount && !pw_.change && !pwText_.empty()) {  // A310: the old one is typed
      pwOld_ = std::move(pwText_);
      pwText_.clear();
      pw_.change = true;
      pw_.repeat = false;
      pw_.chars = 0;
      pw_.note.clear();
    }
    else if (k == kKeyBackspace && !pwText_.empty()) {
      while (pwText_.size() > 1 && (static_cast<unsigned char>(pwText_.back()) & 0xC0) == 0x80) pwText_.pop_back();
      pwText_.pop_back();
      --pw_.chars;
    }
    return;
  }
  if (state_ == State::NetEnter && netFailed_ && k == kKeyReturn) { enter(State::CodeName); return; }
  if (state_ == State::NetLost && k == kKeyReturn) { enter(State::CodeName); return; }  // FUN_004c5bd0 0x16 / 0xD
  if (state_ == State::Scores && k == kKeyReturn) { enter(State::CodeName); return; }  // FUN_004c9d50 0x16 / 0xD
  if (state_ == State::RadioScreen) {
    if (radioMemEdit_ >= 0) {  // memory number field
      if (k == kKeyEscape) radioMemCommit(true);
      else if (k == kKeyReturn) radioMemCommit(false);
      else if (k == kKeyBackspace && !radioMemText_.empty()) {
        radioMemText_.pop_back();
        view_->textOverride[radioMemEdit_] = radioMemText_;
      }
      return;
    }
    if (k == kKeyEscape) { radioLeave(); return; }
    if (view_ && view_->focusInput == 60) {  // EDIT 60: Return (0x25 on 0x3C) searches, other keys edit
      if (k == kKeyReturn) {
        if (!radioSearch_.empty()) radioSearchStart();
      } else if (k == kKeyBackspace && !radioSearch_.empty()) {
        radioSearch_.pop_back();
        radioSearchEdited();
      }
      return;
    }
    if (k == kKeyBackspace && !radioInput_.empty()) {
      radioInput_.pop_back();
      if (view_) view_->textOverride[50] = radioInput_;
      return;
    }
    if (k == kKeyReturn) {  // field 50 event 0x25: Chat_AddMessage (rules in World::radioSay)
      if (view_ && view_->focusInput != 50) return;
      if (radioLink_.say) radioLink_.say(radioInput_);
      radioInput_.clear();
      if (view_) view_->textOverride[50] = "";
      radioRefresh();
      return;
    }
    return;
  }
  if ((state_ == State::Options || state_ == State::CodeName) && comboKey(k)) return;  // open combo list (FUN_00567850 0x16)
  if (state_ == State::Options && optionsPage_ == 4 && view_ && keySetKey(k)) return;  // LIST_BOX 1
  if (k == kKeyEscape) {
    if (state_ == State::Department) { leaveDepartment(); return; }
    // owner hub event 0x14 (Esc): an empty account asks 552-554 like Exit (A178); with money it falls through
    if (ownerHubOpen() && player.refinery(refinery.index).account == 0) { leaveOwnerHub(); return; }
    if (state_ == State::CombatSarac) { combatToSea(); return; }  // FUN_004cbad0 0x14 -> 0: closes with the current class
    if (state_ == State::Navigation) { enter(State::World); return; }
    if (state_ == State::City) return;
    if (state_ == State::CodeName) enter(State::Quit);
    else if (state_ == State::World) enter(State::MainMenu);
    else if (state_ != State::Quit) enter(State::CodeName);
    return;
  }
  if (state_ == State::Department && tradeScreen_ && view_ && view_->focusInput >= 0 && tradeLink_.trade) {
    std::string& t = view_->focusInput == 354 ? tradeAmount_ : tradeSay_;
    if (k == kKeyBackspace && !t.empty()) t.pop_back();
    if (k == kKeyEscape) { t.clear(); view_->focusInput = -1; }
    if (k == kKeyReturn) {  // event 0x25 with 0xD: the amount (text 592 / 235) or the chat line
      if (view_->focusInput == 354) {
        bool digits = !t.empty();
        for (char c : t) digits = digits && std::isdigit(static_cast<unsigned char>(c));
        const int r = digits ? tradeLink_.trade->offerCredits(player, std::atoi(t.c_str())) : 592;
        if (r) showOkBox(catalog_.text(r));
      } else if (!t.empty() && tradeLink_.say) {
        tradeLink_.say(t);
      }
      t.clear();
      view_->focusInput = -1;
    }
    tradeRefresh();
    return;
  }
  if (state_ == State::Department && moneyPage() && view_ && view_->focusInput >= 0) {
    std::string& t = view_->focusInput == 404 ? moneyName_ : moneyAmount_;
    if (k == kKeyBackspace && !t.empty()) t.pop_back();
    if (k == kKeyReturn) view_->focusInput = -1;
    view_->textOverride[view_->focusInput >= 0 ? view_->focusInput : 404] = moneyName_;
    view_->textOverride[354] = moneyAmount_;
    return;
  }
  if (state_ == State::Navigation && nav.camera && view_ && view_->focusInput >= 0) {
    if (k == kKeyBackspace && !cameraAddName.empty()) cameraAddName.pop_back();
    if (k == kKeyReturn && !cameraAddName.empty()) cameraAddRequested = true;  // FUN_004d60b0 case 0x25
    view_->textOverride[32] = cameraAddName;
    return;
  }
  if (state_ == State::Refinery && view_ && (view_->focusInput == 704 || view_->focusInput == 778)) {
    std::string& t = view_->focusInput == 704 ? mailText_ : mailSubject_;
    if (k == kKeyBackspace && !t.empty()) t.pop_back();
    if (k == kKeyEscape) view_->focusInput = -1;
    if (k == kKeyReturn) {
      // FUN_005038f0 event 0x25 on 0x2C0: own refinery, online, not gagged (FUN_004c4b80, else 626 / 627) -> 0x61
      if (view_->focusInput == 704 && !t.empty() && online && refinery.own) {
        mailboxPosts.push_back({refinery.index, t});
        t.clear();
      }
      view_->focusInput = -1;
    }
    fillMailbox();
    return;
  }
  if (state_ == State::Refinery && view_ && view_->focusInput >= 681 && view_->focusInput <= 686) {  // price edits
    if (k == kKeyBackspace && !refUi_.priceText.empty()) refUi_.priceText.pop_back();
    if (k == kKeyEscape) {  // the old price back
      refUi_.priceText.clear();
      refUi_.priceEdit = -1;
      view_->focusInput = -1;
    }
    if (k == kKeyReturn) commitUpgradePrice();
    refUi_.redraw(*view_);
    return;
  }
  if (state_ == State::Refinery && view_ && view_->focusInput == 492) {  // FUN_004faa50 event 0x25 on 0x1EC
    if (k == kKeyBackspace && !refAccText_.empty()) refAccText_.pop_back();
    if (k == kKeyEscape) {  // 0x1B: the old text back
      refAccText_.clear();
      view_->focusInput = -1;
    }
    if (k == kKeyReturn) {
      view_->focusInput = -1;
      commitRefineryAccount();
    }
    fillRefineryHub();
    return;
  }
  if (state_ == State::Navigation && view_ && view_->focusInput >= 0) {
    if (k == kKeyBackspace && !navHeightText_.empty()) navHeightText_.pop_back();
    if (k == kKeyReturn || k == kKeyEscape) {  // FUN_005613b0 13/27 end editing -> 0x19 -> 0x25
      view_->focusInput = -1;
      commitNavHeight(k);
    }
    view_->textOverride[26] = navHeightText_;
    return;
  }
  if (view_ && view_->focusInput >= 0) {
    if (k == kKeyBackspace && !playerName.empty()) playerName.pop_back();
    if (k == kKeyReturn) onButton(3);
    view_->textOverride[view_->focusInput] = playerName;
  }
}

std::string utf8ToLatin(const std::string& s) { return utf8ToCp1252(s); }

void FrontEnd::text(const std::string& utf8) {
  if (sp_.active) {  // A309: an address is printable ASCII
    for (char c : utf8)
      if (c > ' ' && c < 0x7F && sp_.text.size() < kMaxServerChars) sp_.text += c;
    sp_.fav = -1;
    sp_.note.clear();
    return;
  }
  if (pw_.active) {  // A303
    if (pwText_.size() + utf8.size() > kMaxPasswordBytes) return;
    for (char c : utf8)
      if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) {
        pwText_ += c;
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++pw_.chars;
      }
    return;
  }
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  if (sub_) {  // NEW_KEY edit 1: length byte 0 of the field (31), characters of its font; report: EDIT 53 (64)
    if (sub_->kind != 1 && sub_->kind != kSubReport) return;
    const int eid = sub_->kind == 1 ? 1 : 53;
    size_t maxLen = sub_->kind == 1 ? 31 : PlayerReport::kMaxSubject;
    const Font* f = nullptr;
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == eid && w.tag == 'h') {
        if (!w.fields.empty() && w.fields[0] > 0) maxLen = size_t(w.fields[0]);
        f = ui_.fontId(w.fontHeight ? w.fontHeight : 13);
      }
    for (char c : utf8ToCp1252(utf8)) {
      const int u = static_cast<unsigned char>(c);
      if (u < 0x20 || (f && u - 0x20 >= f->glyphCount())) continue;
      if (sub_->input.size() < maxLen) sub_->input += c;
    }
    sub_->view.textOverride[eid] = sub_->input;
    return;
  }
  if (!view_ || view_->focusInput < 0) return;
  if (state_ == State::Department && tradeScreen_) {  // 354 amount (9 digits), 400 trade room line (0xFF)
    std::string& t = view_->focusInput == 354 ? tradeAmount_ : tradeSay_;
    const size_t maxLen = view_->focusInput == 354 ? 9 : 0xFF;
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && t.size() < maxLen) t += c;
    tradeRefresh();
    return;
  }
  if (state_ == State::Department && moneyPage()) {  // 404 name (32), 354 amount (9)
    std::string& t = view_->focusInput == 404 ? moneyName_ : moneyAmount_;
    const size_t maxLen = view_->focusInput == 404 ? 32 : 9;
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && t.size() < maxLen) t += c;
    view_->textOverride[view_->focusInput] = t;
    return;
  }
  if (state_ == State::Refinery && (view_->focusInput == 704 || view_->focusInput == 778)) {  // 0xFF / 0x40 characters
    std::string& t = view_->focusInput == 704 ? mailText_ : mailSubject_;
    const size_t maxLen = view_->focusInput == 704 ? 0xFF : 0x40;
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && t.size() < maxLen) t += c;
    fillMailbox();
    return;
  }
  if (state_ == State::Refinery && view_->focusInput >= 681 && view_->focusInput <= 686) {  // digits, 24 bits
    for (char c : utf8ToCp1252(utf8))
      if (std::isdigit(static_cast<unsigned char>(c)) && refUi_.priceText.size() < 8) refUi_.priceText += c;
    refUi_.redraw(*view_);
    return;
  }
  if (state_ == State::Refinery && view_->focusInput == 492) {  // EDIT 0x1EC: length = DLG byte 0
    size_t maxLen = 9;
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == 492 && !w.fields.empty() && w.fields[0] > 0) maxLen = size_t(w.fields[0]);
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && refAccText_.size() < maxLen) refAccText_ += c;
    fillRefineryHub();
    return;
  }
  if (state_ == State::Navigation && nav.camera) {  // camera name (field 32, 30 characters)
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && cameraAddName.size() < 30) cameraAddName += c;
    view_->textOverride[32] = cameraAddName;
    return;
  }
  if (state_ == State::RadioScreen) {  // field 50 (EDIT, 255 characters like FUN_0041cef0)
    if (radioMemEdit_ >= 0) {  // EDIT field with 3 characters (DLG byte 0)
      for (char c : utf8ToCp1252(utf8))
        if (static_cast<unsigned char>(c) >= 0x20 && radioMemText_.size() < 3) radioMemText_ += c;
      view_->textOverride[radioMemEdit_] = radioMemText_;
      return;
    }
    if (view_->focusInput == 60) {  // EDIT 60: 32 characters (DLG byte 0)
      for (char c : utf8ToCp1252(utf8))
        if (static_cast<unsigned char>(c) >= 0x20 && radioSearch_.size() < 32) radioSearch_ += c;
      radioSearchEdited();
      return;
    }
    if (view_->focusInput != 50) return;
    for (char c : utf8ToCp1252(utf8))
      if (static_cast<unsigned char>(c) >= 0x20 && radioInput_.size() < 0xFF) radioInput_ += c;
    view_->textOverride[50] = radioInput_;
    return;
  }
  if (state_ == State::Navigation) {  // TELEPORT / AUTOPILO field 26 (same class)
    // FUN_005613b0: every character 0x20..0xFF the field's font has (FUN_0048cfc0: c - 0x20 < count) up to the
    // length +0x144 (DLG byte 0 of field 26)
    size_t maxLen = 5;
    const Font* f = nullptr;
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == 26) {
        if (!w.fields.empty()) maxLen = size_t(w.fields[0]);
        f = ui_.fontId(w.fontHeight ? w.fontHeight : 13);
      }
    for (char c : utf8ToCp1252(utf8)) {
      const int u = static_cast<unsigned char>(c);
      if (u < 0x20 || (f && u - 0x20 >= f->glyphCount())) continue;
      if (navHeightText_.size() < maxLen) navHeightText_ += c;
    }
    view_->textOverride[26] = navHeightText_;
    return;
  }
  for (char c : utf8ToCp1252(utf8)) {
    if (static_cast<unsigned char>(c) >= 0x20 && playerName.size() < 16) {
      playerName += c;
      if (mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
    }
  }
  view_->textOverride[view_->focusInput] = playerName;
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

void FrontEnd::stockReceived(int r, const std::array<int, 4>& regs, const std::vector<std::pair<int, int>>& goods) {
  // 0x4D / 0x48: the server's stock replaces the own copy; the regulators of the shown refinery go to the hub
  // (DAT_00643534, A256)
  player.refinery(r).eco.goods = goods;
  if (state_ != State::Refinery || !view_ || refinery.index != r || !refinery.own) return;
  for (int i = 0; i < 4; ++i) priceRegs_[i] = regs[size_t(i)];
  if (refScreen_ == RefineryScreens::Screen::Hub) refreshRefinery();
  else refUi_.redraw(*view_);
}

void FrontEnd::sellInfoReceived(int r, bool cityOwned, long account, int total, const std::array<int, 4>& regs) {
  sellInfo_ = {r, cityOwned, account, total, regs};  // 0x5E: refinery +0x84 / +0x88.. of the visited refinery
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
