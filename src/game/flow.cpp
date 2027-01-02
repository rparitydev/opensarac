#include "game/flow.h"
#include "core/math_constants.h"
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

std::string FrontEnd::cityNameBySel(int sel) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};
  return sel >= 1 && sel <= 6 ? cityName(kWorld[sel]) : std::string();
}

// city +0x120 (Name of the .CIT, '_' -> ' ') of the world city index c
std::string FrontEnd::cityName(int worldCity) const {
  if (cityNames_.empty())
    for (const City& ci : loadAllCities(vfs_)) cityNames_.push_back(ci.name);
  return worldCity >= 0 && size_t(worldCity) < cityNames_.size() ? cityNames_[size_t(worldCity)] : std::string();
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
    case State::RadioScreen:
      openRadioDialog();
      break;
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
      openDepartmentDialog();
      break;
    case State::Refinery:
      openRefineryDialog();
      break;
    case State::Navigation:
      openNavigationDialog();
      break;
    case State::Options:
      openOptionsDialog();
      break;
    case State::World:
    case State::Quit:
      view_.reset();
      break;
  }
  if (s == State::Department || s == State::Refinery) startDescribe();  // handler 0xD (vtable +4 with 1001..1003)
}

// the radio screen: CHAT_SUB.DLG at sea, the agents' room of a city online (A54)
void FrontEnd::openRadioDialog() {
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
}

// a department of the city, of an outpost or the cargo / money screen at sea
void FrontEnd::openDepartmentDialog() {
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
}

// a refinery screen: the own refinery's sub screens, the hub of the remote list or the customer screen
void FrontEnd::openRefineryDialog() {
  const ShipClass classInfo = classes_.empty() ? ShipClass{} : classes_[size_t(player.shipClass)];
  std::string dlg =
      refinery.own ? RefineryScreens::dialogFor(refScreen_, classInfo.refOwnerDialog, classInfo.refManPlantDialog)
                   : classInfo.refCustomerDialog;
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
      for (int refineryIndex : refRemoteList_) names.push_back(refineryInfoFor(refineryIndex).name);
      view_->linesOverride[660] = names;
      view_->lineHighlight[660] = refRemoteSel_;
    }
    view_->textOverride[712] = refinery.owner;                  // owner (player / city)
    {  // DLG default e.g. "Stadt:Passage": its label up to ':' (the edition's language) + the city
      std::string label;
      for (const Widget& widget : view_->dlg.widgets)
        if (widget.id == 713 && !widget.texts.empty())
          label = widget.texts.front().substr(0, widget.texts.front().find(':') + 1);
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
        const long distanceCm = long(std::sqrt(dx * dx + dz * dz));
        view_->textOverride[652 + 10 * i] = cityNameBySel(i + 1) + ":";
        view_->textOverride[653 + 10 * i] = std::to_string(distanceCm / 100) + " " + catalog_.text(60);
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
      for (int& regulator : refUi_.regulators) regulator = 0;
      if (online && visitingRef_ != refinery.index && !refRemote_) {  // FUN_004ad2b0: 0x79 byte 4 = 1
        refineryVisits.push_back({refinery.index, true});
        visitingRef_ = refinery.index;
      }
      refUi_.attach(*view_, RefineryScreens::Screen::Customer, foreignEco_);
      applySellInfo();
    }
  }
}

// the navigation screens: dormant question, camera, teleport, autopilot
void FrontEnd::openNavigationDialog() {
  if (nav.dormant) {  // GO_DORM.DLG: question 20/21, or the depth warning 29..34 (FUN_004d6e30 case 0xd)
    if (openDialog("DLG\\NAVIG\\GO_DORM.DLG")) {
      for (int id = 20; id <= 35; ++id) view_->hidden.insert(id);
      for (int id : nav.tooDeep ? std::vector<int>{29, 30, 31, 32, 33, 34} : std::vector<int>{20, 21}) view_->hidden.erase(id);
    }
    return;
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
}

// the options pages
void FrontEnd::openOptionsDialog() {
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
        for (const Widget& keySetWidget : ks->widgets)
          if (keySetWidget.tag == 'j' && keySetWidget.id == 2) {
            sf = keySetWidget.scrollFields;
            si = keySetWidget.scrollImages;
          }
      for (Widget& widget : view_->dlg.widgets)
        if (widget.tag == 'j' && widget.id == 20 && widget.texts.size() >= 2) {
          for (const ScreenChoice& choice : screenChoices) widget.texts.push_back(choice.line);
          if (widget.scrollFields.empty()) {
            widget.scrollFields = sf;
            widget.scrollImages = si;
          }
        }
    }
  }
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

void FrontEnd::enterCity(int worldCityIndex) {
  currentCity = worldCityIndex;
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
        for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * kTwoPi / 4096.0));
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
}  // namespace sarac
