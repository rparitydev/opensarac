// FrontEnd (game/flow.h), money page, transfers and licences.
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
}  // namespace sarac
