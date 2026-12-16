#include "game/trade.h"


#include "core/catalog.h"
#include "game/cargo.h"
#include "game/moneylog.h"
#include "game/shop.h"

namespace sarac {

namespace {
std::optional<inv::Item> itemAt(const Player& p, int bay) {
  for (const inv::Item& e : inv::itemsOf(p))
    if (e.bay == bay) return e;
  return std::nullopt;
}
}  // namespace

void Trade::open(int partner) {
  close();
  partner_ = partner;
  changed_ = true;
}

void Trade::close() {
  // event 0x15: DAT_0064339c / 643380 / 6433f4 / 643358 = 0, the partner's item freed, held item back (FUN_0040e760(0))
  partner_ = 0;
  held_ = -1;
  marked_.clear();
  credits_ = 0;
  creditsHeld_ = creditsMarked_ = waiting_ = sending_ = false;
  giving_.reset();
  partnerItem_.reset();
  partnerCredits_ = 0;
  out_.clear();
  changed_ = true;
}

bool Trade::offerItem(const Player& p, int bay) {
  // event 0x1B on a cargo field (FUN_00410210 -> FUN_0040e890): an item there is held; a held credits offer ends
  // (DAT_00643354 = 0); online 0x2F with its 6 bytes (vtable +0x140)
  if (!isOpen() || waiting_) return false;
  const int a = cargo::anchorOf(p, bay);
  const auto it = a >= 0 ? itemAt(p, a) : std::nullopt;
  if (!it) return false;
  if (creditsHeld_) {
    creditsHeld_ = false;
    if (!creditsMarked_) credits_ = 0;
  }
  held_ = a;
  out_.push_back({OfferItem, 0, 0, *it});
  changed_ = true;
  return true;
}

int Trade::offerCredits(const Player& p, int amount) {
  // money dialog (event 0x25 with 0xD, asm FUN_004ed820 0x768..): <= 0 -> text 592 "Ungültiger Credit-Betrag
  // eingegeben."; above the own credits (+0x3C8) -> 235 "Du hast nicht genug Credits"; else held, 0x30
  if (!isOpen() || waiting_) return 0;
  if (amount <= 0) return 592;
  if (amount > p.credits) return 235;
  held_ = -1;
  credits_ = amount;
  creditsHeld_ = true;
  creditsMarked_ = false;
  out_.push_back({OfferCredits, 0, amount, {}});
  changed_ = true;
  return 0;
}

void Trade::withdraw() {
  if (!isOpen() || waiting_) return;
  held_ = -1;
  if (creditsHeld_ && !creditsMarked_) credits_ = 0;
  creditsHeld_ = false;
  out_.push_back({Withdraw, 0, 0, {}});  // 0x31
  changed_ = true;
}

void Trade::mark() {
  // DAT_005d32ec: the held item gets vtable +0x13C(1) and is put back (FUN_0040e9a0(1)); held credits: DAT_0064334c = 1;
  // both followed by 0x31
  if (!isOpen() || waiting_) return;
  if (held_ >= 0) {
    if (!marked_.insert(held_).second) marked_.erase(held_);
  } else if (creditsHeld_) {
    creditsMarked_ = true;
  } else {
    return;
  }
  held_ = -1;
  creditsHeld_ = false;
  out_.push_back({Withdraw, 0, 0, {}});
  changed_ = true;
}

bool Trade::transfer(const Player& p, int64_t nowMs) {
  if (!isOpen() || waiting_) return false;
  if (held_ >= 0) {
    const auto it = itemAt(p, held_);
    if (!it) return false;
    out_.push_back({GiveItem, 0, 0, *it});
    giving_ = it;
  } else if (creditsHeld_ && credits_ > 0) {
    out_.push_back({GiveCredits, 0, credits_, {}});
  } else {
    return false;
  }
  sending_ = false;
  waiting_ = true;
  sentMs_ = nowMs;
  changed_ = true;
  return true;
}

bool Trade::sendAll(const Player& p, int64_t nowMs) {
  if (!isOpen() || waiting_) return false;
  sending_ = true;
  if (!sendNext(p, nowMs)) {
    sending_ = false;
    return false;
  }
  return true;
}

// asm FUN_004ed820 0x1D DAT_005d32e8 (243) and FUN_004ecf50 after an answer: no held credits -> the held item, else the first
// marked one (FUN_0040e9d0); none -> the marked credits (0x30 + 0x33) or nothing; item: 0x2F + 0x32
bool Trade::sendNext(const Player& p, int64_t nowMs) {
  std::optional<inv::Item> it;
  if (!creditsHeld_) {
    if (held_ < 0)
      for (int b : marked_)
        if (cargo::anchorOf(p, b) == b) { held_ = b; break; }
    if (held_ >= 0) it = itemAt(p, held_);
  }
  if (it) {
    out_.push_back({OfferItem, 0, 0, *it});
    out_.push_back({GiveItem, 0, 0, *it});
    giving_ = it;
  } else if (creditsHeld_ || creditsMarked_) {
    if (credits_ <= 0) return false;
    out_.push_back({OfferCredits, 0, credits_, {}});
    out_.push_back({GiveCredits, 0, credits_, {}});
  } else {
    return false;
  }
  waiting_ = true;
  sentMs_ = nowMs;
  changed_ = true;
  return true;
}

void Trade::receive(Player& p, const Msg& m, int64_t nowMs) {
  if (!isOpen()) return;  // DAT_006433f0 == 2 (the trade dialog)
  changed_ = true;
  switch (m.kind) {
    case OfferItem:  // FUN_004ecee0: FUN_00410f10 from the 6 bytes, +0x2C = -1
      partnerItem_ = m.item;
      partnerCredits_ = 0;
      break;
    case OfferCredits:  // FUN_004ed7b0: the item freed, DAT_006433e4 = n
      partnerItem_.reset();
      partnerCredits_ = m.amount;
      break;
    case Withdraw:  // FUN_004ece70
      partnerItem_.reset();
      partnerCredits_ = 0;
      break;
    case GiveItem: {  // FUN_004ed4b0: Cargo_PutBack FUN_0040e760 -> 0x34 1 + money.dat "Empfangen", else 0x34 2 + 230
      const CatalogItem* ci = cat_.find(m.item.id);
      int anchor = -1;
      const int state = m.item.state == 1 ? 1 : 0;
      if (ci && cargo::place(p, *ci, -1, state, &anchor) && anchor >= 0) {
        const size_t b = size_t(anchor);
        if (b < p.cargoFill.size()) p.cargoFill[b] = m.item.fill;
        if (b < p.cargoAmmo.size()) p.cargoAmmo[b] = m.item.ammo;
        if (b < p.cargoDamage.size()) p.cargoDamage[b] = m.item.damage;
        if (b < p.cargoUpgrades.size()) p.cargoUpgrades[b] = m.item.upgrades;
        if (b < p.cargoPacked.size()) p.cargoPacked[b] = m.item.packed;
        out_.push_back({Answer, Taken, 0, {}});
        logItem(m.item, 4);
      } else {
        out_.push_back({Answer, NoRoom, 0, {}});
        message_ = 230;
      }
      partnerItem_.reset();
      break;
    }
    case GiveCredits:  // FUN_004ed6c0: +0x3C8 += n, money.dat (text 96 "Geld", kind 4), 0x34 4
      if (m.amount > 0) {
        p.credits += m.amount;
        if (onMoney) onMoney(cat_.text(96), 4, 3, 0, m.amount);
        out_.push_back({Answer, CreditsTaken, 0, {}});
      }
      partnerCredits_ = 0;
      break;
    case Answer:
      if (!waiting_) break;
      if (m.answer == Taken && giving_) {  // 4ed21b: the held item out (FUN_0040ea40), money.dat "Senden", next one
        const int bay = held_;
        logItem(*giving_, 3);
        marked_.erase(bay);
        if (bay >= 0 && cargo::anchorOf(p, bay) == bay) cargo::remove(p, bay);
        held_ = -1;
        giving_.reset();
        waiting_ = false;
        if (!sending_ || !sendNext(p, nowMs)) sending_ = false;
      } else if (m.answer == CreditsTaken && credits_ > 0) {  // 4ecf7d: +0x3C8 -= n, money.dat, then the items
        p.credits -= credits_;
        if (onMoney) onMoney(cat_.text(96), 3, 3, 0, credits_);  // asm 0x4ed00b: sum = n
        credits_ = 0;
        creditsHeld_ = creditsMarked_ = false;
        waiting_ = false;
        if (!sending_ || !sendNext(p, nowMs)) sending_ = false;
      } else {  // 2: 364 "Dein Partner hat nicht genug Laderaum" (4ed1ab); 8: too late -> 290
        waiting_ = sending_ = false;
        giving_.reset();
        message_ = m.answer == NoRoom ? 364 : 290;
      }
      break;
    default:
      break;
  }
}

void Trade::tick(int64_t nowMs) {
  if (waiting_ && nowMs - sentMs_ > 12000) {
    waiting_ = sending_ = false;
    giving_.reset();
    message_ = 290;
    changed_ = true;
  }
}

void Trade::logItem(const inv::Item& it, int kind) {
  // asm 0x4ed29f..: FUN_004c3430(partner name, name +0xC, kind 3 / 4, unit +0x30 != 0, +0x110 amount, 0) and the
  // continuation line (+0x11C) with +0x12C / +0x120
  if (!onMoney) return;
  const CatalogItem* ci = cat_.find(it.id);
  if (!ci) return;
  const DeviceMoney d = deviceMoney(cat_, *ci, it.fill, -1, it.packed != 0);
  onMoney(d.name, kind, d.unit, d.qty, 0);
}

}  // namespace sarac
