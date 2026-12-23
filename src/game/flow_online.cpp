// FrontEnd (game/flow.h), game start, server prompt, password, connection state and combat mode.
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
}  // namespace sarac
