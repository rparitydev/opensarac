// FrontEnd (game/flow.h), outposts, the describe function, cargo and trade at sea, leaving a department.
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
}  // namespace sarac
