// FrontEnd (game/flow.h), input: buttons, clicks, mouse, scroll bars, keys and text.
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


void FrontEnd::onButton(int id) {
  switch (state_) {
    case State::RadioScreen:  // FUN_004e8ad0
      radioButton(id);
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
      cityButton(id);
      break;
    case State::Options:
      optionsButton(id);
      break;
    case State::Navigation:
      navigationButton(id);
      break;
    case State::Refinery:
      refineryButton(id);
      break;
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

// a button of the radio screen (FUN_004e8ad0)
void FrontEnd::radioButton(int id) {
  if (id == 46) { radioLeave(); return; }  // 0x1D 0x2E: DAT_0062009c = 0x2E, back to the sea / departments
  if (id == 61 && !view_->disabled.count(61)) { radioSearchStart(); return; }  // 0x1D 0x3D
  if (id == 60 && !radioLink_.combat) {  // EDIT 60 gets the focus (in combat +0x16C = 0: no input)
    if (radioMemEdit_ >= 0) radioMemCommit(true);
    view_->focusInput = 60;
    return;
  }
  if (id == 50 && !view_->disabled.count(50)) { view_->focusInput = 50; return; }
  if (id == 45 && !view_->hidden.count(45) && radioLink_.priv) {  // 0x1D 0x2D: FUN_0041eab0
    radioLink_.priv->leave(radioLink_.ownStation);
    radioPrivSeen_ = 0;
    radioRefresh();
    return;
  }
  if (id == 43) {  // 0x1D 0x2B (asm 0x4ea6f3): KEYDIAL, FUN_0041e700, FUN_004e60d0, FUN_004e8980
    radioSaveLog();
    // A54: FUN_004e60d0 opens CHAT_LOS.DLG at sea / CHAT_LOC.DLG with DAT_005dbd44 (the city's room),
    // "Chat-Nachrichten wurden gespeichert", handler FUN_004e6030
    openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_LOC.DLG" : "DLG\\CHAT\\CHAT_LOS.DLG", kSubLogDone);
    radioRefresh();
    return;
  }
  if (id == 44 && !view_->hidden.count(44) && radioLink_.radio) {  // 0x1D 0x2C: +0xC = 1, 44 off, grey 54 on
    radioLink_.radio->book();
    radioRefresh();
    return;
  }
  if (id >= 12 && id <= 14 && !view_->disabled.count(id)) {  // EDIT fields of the memory numbers
    if (radioMemEdit_ >= 0 && radioMemEdit_ != id) radioMemCommit(true);
    radioMemEdit_ = id;
    radioMemText_ = view_->textOverride[id];
    view_->focusInput = id;
    return;
  }
  if (id >= 37 && id <= 39 && !view_->disabled.count(id)) { radioPageSet(30 + id - 37); return; }  // 0x1A 0x25..0x27
  if (id >= 81 && id <= 84 && radioLink_.radio && id - 81 != radioLink_.radio->currentSlot()) {  // 0x1A 0x51..0x54
    radioLink_.radio->setCurrent(id - 81);
    radioRefresh();
  }
}

// a region of the city screen: the departments (region ids -> departments (React0.cpp FUN_004c8a30))
void FrontEnd::cityButton(int id) {
  // event 0x1A (asm 0x4c963f..0x4c9684): an id of the region list DAT_005c9b24 is ignored when banned
  // (DAT_00642f20 == 3) and > 10, then whenever the price table is not valid (*DAT_00642824 == 0: online until
  // the server's 0x1F after City_DepartmentHandler 0xD cleared it) - leaving included (A245)
  if (cityRegionListed(id) && !economy().valid) return;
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
    RadioLink link;
    if (cityRadio && cityRadio(link) && link.radio) {  // online (A54): the radio screen of the city
      link.inCity = true;
      openRadioScreen(link);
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
}

// a button of the options pages
void FrontEnd::optionsButton(int id) {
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
}

// a button of the navigation screens
void FrontEnd::navigationButton(int id) {
  if (nav.dormant) {
    if (id == 6) { dormantConfirmed = true; enter(State::World); }  // "Ok"
    else if (id == 11) enter(State::World);                         // "Abbrechen"
    else if (id == 2 || id == 4) {                                  // Autopilot / Kameras
      NavInfo navInfo = nav;
      navInfo.dormant = false;
      navInfo.camera = id == 4;
      openNavigation(navInfo);
    }
    return;
  }
  if (id == 5) {  // "Ruhemodus" (AUTOPILO / PHOTO): GO_DORM.DLG
    NavInfo navInfo = nav;
    navInfo.dormant = true;
    navInfo.camera = navInfo.teleport = false;
    openNavigation(navInfo);
    return;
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
      NavInfo navInfo = nav;
      navInfo.camera = false;
      openNavigation(navInfo);
    } else if (id == 11) {
      enter(State::World);
    }
    return;
  }
  if (id == 4) {  // AUTOPILO "Kameras" -> camera screen (mode 0x82)
    NavInfo navInfo = nav;
    navInfo.camera = true;
    navInfo.newCamera = false;
    openNavigation(navInfo);
    return;
  }
  if (nav.teleport && id == 6) {  // FUN_004db770 case 0x1D button 6 (asm 0x4dc1..0x4dc5)
    if (!nav.navSet) return;          // DAT_006432a0
    for (char ch : navHeightText_)  // FUN_0057afb8: a non-digit (spaces allowed) -> OK box 613
      if (ch != ' ' && !(ch >= '0' && ch <= '9')) {
        showOkBox(catalog_.text(613));
        return;
      }
    const int height = std::atoi(navHeightText_.c_str());  // FUN_0057925b (atol)
    navHeightValue_ = height;
    if (height < 4) {  // "... kann nicht niedriger sein als 4"
      openNavMsg(0x17, "4");
      return;
    }
    const float groundY = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
    const int maxH = int(((nav.sea - groundY) + 0x733c) / 100);
    if (maxH < height) {  // "... nicht größer sein als <max>"
      openNavMsg(0x1d, std::to_string(maxH));
      return;
    }
    // water depth 5000..390000 (DAT_005c718c)
    const float depthCm = nav.sea + float(300 - height) * 100.0f - groundY;
    if (depthCm > 390000.0f || depthCm < 5000.0f) {  // question: dangerous depth
      openNavMsg(0x29, "");
      return;
    }
    const int cost = teleportLine(height).cost;  // DAT_006431d8 from FUN_004d9390
    if (!player.debug && player.credits < cost) { openNavMsg(0x2f, ""); return; }  // "Du hast nicht genügend Credits"
    if (online) {  // priced by the server (A258)
      PurchaseOut purchase;
      purchase.kind = 5;
      purchase.level = height;
      purchase.x = int(nav.navX);
      purchase.z = int(nav.navZ);
      purchase.items = inv::itemsOf(player);
      purchase.ship = inv::shipOf(player);
      purchase.credits = player.credits;
      purchase.shipClass = player.shipClass;
      purchaseOut.push_back(std::move(purchase));
    }
    if (!player.debug) player.credits -= cost;  // FUN_004db770: not with +0x530
    if (cost > 0) addMoneyRecord("", catalog_.text(214), 0, 1, 0, cost);  // 0x4dc493: DAT_006432c4 (bss) = ""
    nav.height = height;
    teleportConfirmed = true;
    enter(State::World);
    return;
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
}

// a button of the refinery screens
void FrontEnd::refineryButton(int id) {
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
    const int row = id >= 185 ? id - 185 : id >= 179 ? id - 179 : id >= 175 ? id - 175 : id - 170;
    const int step = id >= 185 ? -10 : id >= 179 ? -1 : id >= 175 ? 10 : 1;
    if (row < 4) {
      if (step == -1) {
        if (priceRegs_[row] > -100) --priceRegs_[row];
      } else {
        priceRegs_[row] = std::clamp(priceRegs_[row] + step, -100, 999);
      }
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
      for (size_t line : mailMarked_)
        if (line < mailbox_.size()) rep.times.push_back(mailbox_[line].time);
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

void FrontEnd::key(int sdlKeycode) {
  subRestore();  // the top dialog may have ended (the one beneath is the top again)
  // the calibration screen has the frame handler (DAT_0063514c)
  if (calib_.kind != 0) { calibKey(sdlKeycode); return; }
  if (sp_.active || (state_ == State::CodeName && sdlKeycode == kKeyF2 && !sub_)) {  // A309
    serverKey(sdlKeycode);
    return;
  }
  if (sub_) {  // FUN_00434760: Esc ends the sub dialog; NEW_KEY: Return with a name -> result 1 (FUN_00462d60)
    // FUN_004cc140 event 0x16, key 0xD
    if (sub_->kind == kSubHelp && sdlKeycode == kKeyReturn) { closeSub(0); return; }
    if (sub_->kind == kSubPrivInvite) {  // FUN_004e4c10 0x16: Y / y / 0x84 / 0xA4 / Return -> 2, N / n.. -> 3; Esc 3
      const bool yes = sdlKeycode == kKeyReturn || sdlKeycode == 'y';
      const bool no = sdlKeycode == kKeyEscape || sdlKeycode == 'n';
      if (yes || no) {
        endSub();
        if (radioLink_.priv) radioLink_.priv->answer(yes);
      }
      return;
    }
    if (sub_->kind == kSubPrivLeft) {  // FUN_004e41c0 0x16: Return ends it; Esc ends any dialog (FUN_00434760)
      if (sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) endSub();
      return;
    }
    if (sub_->kind == kSubPrivWait) {  // OK (shown with a result) by Return / Esc
      if ((sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) && !sub_->view.hidden.count(3)) {
        endSub();
        if (radioLink_.priv) radioLink_.priv->closeWait();
      }
      return;
    }
    if (sub_->kind == kSubReport) {  // Esc: 0x14 -> DAT_0062009c = 3; EDIT 53 takes Backspace
      if (sdlKeycode == kKeyEscape) endSub();
      else if (sdlKeycode == kKeyBackspace && !sub_->input.empty()) {
        sub_->input.pop_back();
        sub_->view.textOverride[53] = sub_->input;
      }
      return;
    }
    if (sub_->kind == kSubReportDone) {
      if (sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) endSub();
      return;
    }
    if (sub_->kind == kSubLogDone) {  // FUN_004e6030 0x16 (jump table 0x4e60a8): Return (0xD) ends it, any other key
      // KEYDIAL and the end (0x4e6057); Esc ends any dialog (FUN_00434760)
      if (sdlKeycode != kKeyReturn && sdlKeycode != kKeyEscape && mixer_) mixer_->play(Sfx::KeyDial, 0.5f);
      endSub();
      return;
    }
    if (sub_->kind == kSubRadioMenu) {  // FUN_004e3c80: 0x16 Return -> row +0x88 - 1; Esc (0x15) -> -1
      const auto hl = sub_->view.lineHighlight.find(1);
      // asm 0x4e3f82: Return takes the marked row (+0x88 - 1) without the grey test; FUN_004e8580 ignores grey rows
      if (sdlKeycode == kKeyReturn && hl != sub_->view.lineHighlight.end()) closeSub(hl->second);
      else if (sdlKeycode == kKeyEscape) closeSub(-1);
      return;
    }
    if (sdlKeycode == kKeyEscape) {
      if (sub_->kind == 1) sub_->input.clear();
      closeSub(0);
    } else if (sub_->kind == 1) {
      if (sdlKeycode == kKeyBackspace && !sub_->input.empty()) sub_->input.pop_back();
      if (sdlKeycode == kKeyReturn && !sub_->input.empty()) { closeSub(1); return; }
      sub_->view.textOverride[1] = sub_->input;
    }
    return;
  }
  if (keyCap_.active) return;  // the platform hands keys to captureKey / captureKeyUp
  if (navMsg_) {  // FUN_00434760: Esc -> handler returns 1 -> the dialog ends without a button id
    if (sdlKeycode == kKeyEscape) closeNavMsg(0);
    return;
  }
  if (questionOpen()) {
    if (sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) answerQuestion(sdlKeycode == kKeyReturn);
    return;
  }
  if (!okBox_.empty()) {
    if (sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) okBox_.clear();
    return;
  }
  if (licence_) {  // FUN_00434760: Esc ends the sub dialog
    if (sdlKeycode == kKeyEscape) licenceClick(998);
    return;
  }
  if (state_ == State::Intro) { enter(State::CodeName); return; }
  if (pw_.active) {  // A303
    if (sdlKeycode == kKeyEscape) enter(State::CodeName);
    else if (sdlKeycode == kKeyReturn) passwordEntered();
    else if (sdlKeycode == kKeyF3 && !pw_.newAccount && !pw_.change && !pwText_.empty()) {
      // A310: the old one is typed
      pwOld_ = std::move(pwText_);
      pwText_.clear();
      pw_.change = true;
      pw_.repeat = false;
      pw_.chars = 0;
      pw_.note.clear();
    }
    else if (sdlKeycode == kKeyBackspace && !pwText_.empty()) {
      while (pwText_.size() > 1 && (static_cast<unsigned char>(pwText_.back()) & 0xC0) == 0x80) pwText_.pop_back();
      pwText_.pop_back();
      --pw_.chars;
    }
    return;
  }
  if (state_ == State::NetEnter && netFailed_ && sdlKeycode == kKeyReturn) { enter(State::CodeName); return; }
  // Return on the lost-connection screen (FUN_004c5bd0 0x16 / 0xD) and on the scores (FUN_004c9d50 0x16 / 0xD)
  if (state_ == State::NetLost && sdlKeycode == kKeyReturn) { enter(State::CodeName); return; }
  if (state_ == State::Scores && sdlKeycode == kKeyReturn) { enter(State::CodeName); return; }
  if (state_ == State::RadioScreen) {
    if (radioMemEdit_ >= 0) {  // memory number field
      if (sdlKeycode == kKeyEscape) radioMemCommit(true);
      else if (sdlKeycode == kKeyReturn) radioMemCommit(false);
      else if (sdlKeycode == kKeyBackspace && !radioMemText_.empty()) {
        radioMemText_.pop_back();
        view_->textOverride[radioMemEdit_] = radioMemText_;
      }
      return;
    }
    if (sdlKeycode == kKeyEscape) { radioLeave(); return; }
    if (view_ && view_->focusInput == 60) {  // EDIT 60: Return (0x25 on 0x3C) searches, other keys edit
      if (sdlKeycode == kKeyReturn) {
        if (!radioSearch_.empty()) radioSearchStart();
      } else if (sdlKeycode == kKeyBackspace && !radioSearch_.empty()) {
        radioSearch_.pop_back();
        radioSearchEdited();
      }
      return;
    }
    if (sdlKeycode == kKeyBackspace && !radioInput_.empty()) {
      radioInput_.pop_back();
      if (view_) view_->textOverride[50] = radioInput_;
      return;
    }
    if (sdlKeycode == kKeyReturn) {  // field 50 event 0x25: Chat_AddMessage (rules in World::radioSay)
      if (view_ && view_->focusInput != 50) return;
      if (radioLink_.say) radioLink_.say(radioInput_);
      radioInput_.clear();
      if (view_) view_->textOverride[50] = "";
      radioRefresh();
      return;
    }
    return;
  }
  if ((state_ == State::Options || state_ == State::CodeName) && comboKey(sdlKeycode)) return;  // open combo list (FUN_00567850 0x16)
  if (state_ == State::Options && optionsPage_ == 4 && view_ && keySetKey(sdlKeycode)) return;  // LIST_BOX 1
  if (sdlKeycode == kKeyEscape) {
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
    if (sdlKeycode == kKeyBackspace && !t.empty()) t.pop_back();
    if (sdlKeycode == kKeyEscape) { t.clear(); view_->focusInput = -1; }
    if (sdlKeycode == kKeyReturn) {  // event 0x25 with 0xD: the amount (text 592 / 235) or the chat line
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
    if (sdlKeycode == kKeyBackspace && !t.empty()) t.pop_back();
    if (sdlKeycode == kKeyReturn) view_->focusInput = -1;
    view_->textOverride[view_->focusInput >= 0 ? view_->focusInput : 404] = moneyName_;
    view_->textOverride[354] = moneyAmount_;
    return;
  }
  if (state_ == State::Navigation && nav.camera && view_ && view_->focusInput >= 0) {
    if (sdlKeycode == kKeyBackspace && !cameraAddName.empty()) cameraAddName.pop_back();
    if (sdlKeycode == kKeyReturn && !cameraAddName.empty()) cameraAddRequested = true;  // FUN_004d60b0 case 0x25
    view_->textOverride[32] = cameraAddName;
    return;
  }
  if (state_ == State::Refinery && view_ && (view_->focusInput == 704 || view_->focusInput == 778)) {
    std::string& t = view_->focusInput == 704 ? mailText_ : mailSubject_;
    if (sdlKeycode == kKeyBackspace && !t.empty()) t.pop_back();
    if (sdlKeycode == kKeyEscape) view_->focusInput = -1;
    if (sdlKeycode == kKeyReturn) {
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
    if (sdlKeycode == kKeyBackspace && !refUi_.priceText.empty()) refUi_.priceText.pop_back();
    if (sdlKeycode == kKeyEscape) {  // the old price back
      refUi_.priceText.clear();
      refUi_.priceEdit = -1;
      view_->focusInput = -1;
    }
    if (sdlKeycode == kKeyReturn) commitUpgradePrice();
    refUi_.redraw(*view_);
    return;
  }
  if (state_ == State::Refinery && view_ && view_->focusInput == 492) {  // FUN_004faa50 event 0x25 on 0x1EC
    if (sdlKeycode == kKeyBackspace && !refAccText_.empty()) refAccText_.pop_back();
    if (sdlKeycode == kKeyEscape) {  // 0x1B: the old text back
      refAccText_.clear();
      view_->focusInput = -1;
    }
    if (sdlKeycode == kKeyReturn) {
      view_->focusInput = -1;
      commitRefineryAccount();
    }
    fillRefineryHub();
    return;
  }
  if (state_ == State::Navigation && view_ && view_->focusInput >= 0) {
    if (sdlKeycode == kKeyBackspace && !navHeightText_.empty()) navHeightText_.pop_back();
    if (sdlKeycode == kKeyReturn || sdlKeycode == kKeyEscape) {  // FUN_005613b0 13/27 end editing -> 0x19 -> 0x25
      view_->focusInput = -1;
      commitNavHeight(sdlKeycode);
    }
    view_->textOverride[26] = navHeightText_;
    return;
  }
  if (view_ && view_->focusInput >= 0) {
    if (sdlKeycode == kKeyBackspace && !playerName.empty()) playerName.pop_back();
    if (sdlKeycode == kKeyReturn) onButton(3);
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
}  // namespace sarac
