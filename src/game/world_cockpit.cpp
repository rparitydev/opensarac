// World (game/world.h), radio, outpost reports, cockpit modes and the status display.
#include "game/world.h"
#include "game/world_internal.h"

#include "core/own_texts.h"
#include "game/weapon_rules.h"
#include "game/sensor_rules.h"

#include "core/fixmath.h"

#include "game/weapons.h"
#include "game/animal_chase.h"
#include "game/city_news.h"
#include "game/cargo.h"
#include "game/cheats.h"
#include "game/refineries.h"

#include <algorithm>
#include <limits>
#include <chrono>
#include <unordered_map>
#include <set>
#include <cmath>
#include <map>
#include <tuple>
#include <cctype>
#include "core/textfile.h"
#include <cstdio>
#include <cstring>

#include "core/vfs.h"

namespace sarac {
using namespace world_detail;

void World::initRadio() {
  const Radio::Mode m = !combat_ ? Radio::Mode::Full : combatFfa_ ? Radio::Mode::FreeForAll : Radio::Mode::TeamCombat;
  radio_.init(m, homeSelId_, [this](int id) { return catalog_.text(id); }, radioCities_);
  radio_.setNewsSource([this](int city) { return cityNewsFor(city); });
  radio_.refreshNews();  // Game_StartMode 0x476e6e: Radio_SetSlot(3, 0x3DD + city) fills the own news
}

// Radio_FillNews FUN_0041f8a0 with what this world knows. **assumption** A240: offline only the war sources (beacon
// prize, transports of cities at war - wars only in the combat modes) and the start mission {Passage, item 40, 25000 kg}
// (FUN_0047f1d0, A08); attacks and structure missions come from the server (Phase F), the Japanese argument order is
// not swapped
void World::outpostLaunch(int outpost, int platform, int city, bool own, bool refused, const Vec3& pos,
                          const std::array<int, 3>& dir) {
  if (outpost < 0 || outpost >= int(outposts_.size()) || platform < 0 || platform >= int(outposts_[size_t(outpost)].platforms.size())) return;
  if (own) {
    const bool mine = outpostLinks_.pending.outpost == outpost && outpostLinks_.pending.platform == platform;
    outpostLinks_.pending = {};
    if (!mine || refused) return;  // 0x43 FUN_004a5dc0: +0xBC = 0, the device stays
    // FUN_005120e0 with the active CITY_n_CONTROL_BOX: still in the weapon bay?
    const int bay = player_ ? weapons::weaponBay(*player_, player_->activeWeapon) : -1;
    const CatalogItem* it = bay >= 0 ? catalog_.find(player_->cargo[size_t(bay)]) : nullptr;
    if (!it || it->keyword != "CITY_" + std::to_string(city) + "_CONTROL_BOX") return;
    (void)launchControlBox(outpost, platform, city);
    return;
  }
  if (refused) return;
  BoxFlight bf;  // FUN_0051d520 copy at the launcher's start point with his heading
  bf.pos = pos;
  bf.dir = dir;
  bf.outpost = outpost;
  bf.place = platform;
  bf.city = city;
  bf.copy = true;
  if (!flights_.boxModel) flights_.boxModel = model("object\\remote\\contbox\\box.ob");
  flights_.boxes.push_back(bf);
}

void World::applyOutpostBox(int outpost, int platform, int city, int damage, int playerCity, int rank, const std::string& name) {
  if (outpost < 0 || outpost >= int(outposts_.size()) || platform < 0 || platform >= int(outposts_[size_t(outpost)].platforms.size())) return;
  OutpostPart& p = outposts_[size_t(outpost)].platforms[size_t(platform)];
  p.box = city;  // FUN_0051bc50
  p.boxDamage = damage;
  p.ownerCity = playerCity;  // FUN_0051be60
  p.ownerRank = rank;
  p.ownerName = name;
  const std::string msg = controlBoxPlaced(outpost);  // FUN_0051cbb0 + "%s %s" .. 239 with an owner
  if (!msg.empty()) { msg_.text = msg; msg_.nextMs = 5000; }
}

bool World::applyOutpostDamage(int outpost, int platform, int damage, bool destroyed) {
  if (outpost < 0 || outpost >= int(outposts_.size()) || platform < 0 ||
      platform >= int(outposts_[size_t(outpost)].platforms.size()))
    return false;
  Outpost& o = outposts_[size_t(outpost)];
  OutpostPart& p = o.platforms[size_t(platform)];
  if (!destroyed) {  // FUN_0051cc80
    p.boxDamage = damage;
    return false;
  }
  const int ownerBefore = sarac::outpostOwner(o);
  p.box = 0;  // FUN_0051cbf0 -> FUN_0051be40
  p.boxDamage = 0;
  p.ownerCity = p.ownerRank = 0;
  p.ownerName.clear();
  refreshOutpost(outpost);
  if (ownerBefore != 0) {  // "%s %s" + kind + 255 "ist deaktiviert"
    const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
    msg_.text = cityNameBySel(ownerBefore) + " " + catalog_.text(281) + " " + catalog_.text(kindText) + " " +
               catalog_.text(255);
    msg_.nextMs = 5000;
  }
  return true;
}

void World::applyOutpostInfo(int outpost, int home, const std::vector<std::array<int, 4>>& boxes,
                             const std::vector<std::string>& names) {
  if (outpost < 0 || outpost >= int(outposts_.size())) return;
  Outpost& o = outposts_[size_t(outpost)];
  for (size_t k = 0; k < o.platforms.size() && k < boxes.size(); ++k) {
    OutpostPart& p = o.platforms[k];
    p.box = boxes[k][0];
    p.boxDamage = boxes[k][1];
    p.ownerCity = boxes[k][2];
    p.ownerRank = boxes[k][3];
    p.ownerName = k < names.size() ? names[k] : std::string();
  }
  o.home = home;  // +0xC from byte 5
  refreshOutpost(outpost);
}

void World::outpostMission(int outpost, int city, bool start) {
  if (outpost < 0 || outpost >= int(outposts_.size())) return;
  Outpost& o = outposts_[size_t(outpost)];
  if (start) {  // FUN_004a7b10: the home city's -> +0x64, else +0x68
    if (o.home != 0 && o.home == city) o.recapture = city;
    else o.conquest = city;
  } else if (o.recapture == city) {  // FUN_004a7b70
    o.recapture = 0;
  } else if (o.conquest == city) {
    o.conquest = 0;
  }
  radio_.refreshNews();  // FUN_0041f9f0
}

void World::outpostAlarm(int outpost) {
  if (outpost < 0 || outpost >= int(outposts_.size())) return;
  outposts_[size_t(outpost)].attackedMs = int64_t(clockMs_);
  radio_.refreshNews();
}

void World::outpostPlayer(int outpost, int platform, int city, int rank) {
  if (outpost < 0 || outpost >= int(outposts_.size()) || platform < 0 || platform >= int(outposts_[size_t(outpost)].platforms.size())) return;
  outposts_[size_t(outpost)].platforms[size_t(platform)].ownerCity = city;
  outposts_[size_t(outpost)].platforms[size_t(platform)].ownerRank = rank;
}

Radio::News World::cityNewsFor(int city) const {
  CityNewsInput in;
  in.text = [this](int id) { return catalog_.text(id); };
  for (int c = 1; c <= 6; ++c) in.cityName[size_t(c)] = cityNameBySel(c);
  in.atWar = [this](int a, int b) { return atWar(a, b); };
  in.beaconPrize = prizes_.beacon;
  in.transportPrize = prizes_.transport[1];
  in.strategicPrize = prizes_.remote[7];
  in.structurePrize = prizes_.remote[6];
  if (!combat_)  // FUN_004730e0 (full game only)
    for (const CityMission& m : missions())  // offline the start entry, online the server's (0x72 / 0x74)
      if (const CatalogItem* it = catalog_.find(m.id)) in.missions.push_back({m.city, it->name, m.amount});
  for (const Transport& t : transports_.ships)
    in.transports.push_back({t.citySel, mapSquare(t.pos.x, t.pos.z), t.attackedMs, t.phase != 0});
  // FUN_00519370: refineries with an owner city and their last alarm (0x8E); own: the home city (A254)
  for (size_t r = 0; r < refineries_.refineries.size() && r < refineryLinks_.attackedMs.size(); ++r) {
    const Refinery& rf = refineries_.refineries[r];
    const int c = rf.state == 1 && player_ ? player_->lastHome : rf.ownerCity;
    if (c > 0 && refineryLinks_.attackedMs[r] > 0) in.refineries.push_back({c, mapSquare(float(rf.x), float(rf.z)), refineryLinks_.attackedMs[r]});
  }
  // FUN_0051d140: the outposts with their owner, last alarm and missions (online)
  for (const Outpost& o : outposts_)
    in.outposts.push_back({sarac::outpostOwner(o), mapSquare(float(o.x + o.sizeX / 2), float(o.z + o.sizeZ / 2)),
                           o.attackedMs, o.recapture, o.conquest});
  in.nowMs = int64_t(clockMs_);
  const CityNews n = cityNews(city, in);
  return {n.lines, n.newestAttackMs};
}

bool World::radioEnter() {
  // FUN_0045fd10: FUN_00532b60 = cockpit shown and Socrates mode 3; then FUN_0041cc80
  if (view_ != View::Cockpit || cockpitMode_ != 3 || radio_.typing()) return false;
  const int r = radio_.beginInput(jammed());
  if (r > 0) {  // FUN_0043a880(1, 3000, text)
    msg_.text = catalog_.text(r);
    msg_.nextMs = 3000;
  }
  return r == 0;
}

bool World::radioMainChannel() {
  if (view_ != View::Cockpit || cockpitMode_ != 3 || combat_ || radio_.typing()) return false;
  const int r = radio_.beginNumber();
  if (r > 0) {  // FUN_0043a880(1, 3000, DAT_0060ec40)
    msg_.text = catalog_.text(r);
    msg_.nextMs = 3000;
  }
  return r == 0;
}

bool World::radioCycle() {
  if (view_ != View::Cockpit || cockpitMode_ != 3) return false;  // FUN_0045fda0: FUN_00532b60
  radio_.cycle();
  return true;
}

void World::radioText(const std::string& cp1252) {
  for (char c : cp1252) radio_.typeChar(static_cast<unsigned char>(c));
}

void World::radioKey(int c) {
  if (c == 8) radio_.backspace();
  else if (c == 0x1B) radio_.cancel();
  else if (c == 0x0D) {
    if (auto s = radio_.commit()) radioSay(*s);
  }
}

void World::radioSay(const std::string& text) {
  const size_t first = text.find_first_not_of(' ');
  if (first == std::string::npos) return;
  const std::string s = text.substr(first);
  const int ch = radio_.currentChannel();
  // the input is not offered then; in a city (DAT_005dbd44) the jammer does not count (FUN_0041cc80)
  if (!Radio::maySend(ch, radio_.ownCity()) || (jammed() && !radioInCity_ && ch != 3)) return;
  if (ch == 3 && !(ship_ && ship_->usePower(5))) return;  // "Satellit": FUN_004168b0(5)
  // FUN_0041c740 with sender 0: online only sent (FUN_004ac240, 0x08), offline into the log as "Du"
  if (netChat_) radioOut_.push_back({ch, s});
  else radio_.addMessage(ch, Radio::Sender::Own, catalog_.text(29), s, int64_t(clockMs_));
}

// trade dialog 0x36, line 400: on the trade room DAT_00603728 (Chat_AddMessage lets it through while jammed - the
// jam test skips dialog 0x36, asm 0x41c7a0..)
void World::tradeSay(const std::string& text) {
  const size_t first = text.find_first_not_of(' ');
  const int ch = radio_.tradeChannel();
  if (first == std::string::npos || ch == 0 || !netChat_) return;
  radioOut_.push_back({ch, text.substr(first)});
}

std::vector<std::string> World::tradeLines() const {  // FUN_004ef190: "%s : %s" (0x5d3c08), without a sender "%s"
  std::vector<std::string> out;
  for (const Radio::Message* m : radio_.messagesOf(radio_.tradeChannel()))
    out.push_back(m->sender.empty() ? m->text : m->sender + " : " + m->text);
  return out;
}

// Chat_AddMessage FUN_0041c740 (not AOL): channel 1 from a station 1..399 whose proxy exists (FUN_004200d0(station - 1))
// is dropped when it is farther than 100000 (FUN_0054d600 between Player +0x74 and the proxy +0x74). The server sends
// channel 1 only to stations that know the sender (Radio::reaches); the distance is the receiver's own check.
bool World::radioReceive(int channel, const std::string& sender, const std::string& text, int station) {
  if (channel == 1 && station > 0 && station < 400 && radioTooFar(station)) return false;
  return radio_.addMessage(channel, Radio::Sender::Other, sender, text, int64_t(clockMs_), station);
}

bool World::radioTooFar(int station) const {
  const Vec3 me = subPos();
  const float ww = terrain_ ? float(terrain_->width * terrain_->cellSize) : 0.0f;
  const float wd = terrain_ ? float(terrain_->depth * terrain_->cellSize) : 0.0f;
  auto wrap = [](float d, float size) {  // wrapped like updateJammed (FUN_0054d600)
    if (size <= 0) return d;
    if (d > size / 2) return d - size;
    if (d < -size / 2) return d + size;
    return d;
  };
  for (const RemoteSubs::View& v : remote_) {
    if (v.station != station) continue;
    const float dx = wrap(v.pos.x - me.x, ww), dy = v.pos.y - me.y, dz = wrap(v.pos.z - me.z, wd);
    return std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz) > 100000.0;
  }
  return false;  // no proxy: kept
}

void World::loadModeButtons(const char* cabinFile) {
  // Cabin_Load FUN_0040b7b0: command 06 <apparatus> <count> <name> (names like OB$: u8 n, b[i] ^= n + i); apparatus 1
  // = the Socrates mode buttons, images "%s%i" 1..n (FUN_00408ba0). SARACG.CB$: CABIN\buttg, team combat
  // SARACCG.CB$ (State_EnterWorldLoading FUN_00472180): CABIN\scorg
  std::string base = "CABIN\\buttg";
  int count = 5;
  if (auto d = vfs_.read(cabinFile))
    for (size_t i = 0; i < d->size();) {
      const uint8_t cmd = (*d)[i++];
      if (cmd == 0) break;
      int app = 0, n = 0;
      if (cmd == 6 && i + 2 < d->size()) { app = (*d)[i]; n = (*d)[i + 1]; i += 2; }
      else if (cmd != 1) break;  // other commands do not occur in the cockpit files
      if (i >= d->size()) break;
      const size_t len = (*d)[i++];
      std::string s;
      for (size_t k = 0; k < len && i + k < d->size(); ++k) s += char((*d)[i + k] ^ uint8_t(len + k));
      i += len;
      if (cmd == 6 && app == 1) { base = s; count = std::min(5, n); }
    }
  for (auto& b : modeButtons_) b.reset();
  for (int i = 0; i < count; ++i) {
    const std::string n = base + std::to_string(i + 1) + ".CLZ";
    if (auto d = vfs_.read(n))
      if (auto img = decodeImage(n, *d)) modeButtons_[i] = std::make_unique<Image>(std::move(*img));
  }
}

void World::cycleCockpitMode(int dir) {
  playOwn(Sfx::Beep, 0.6f);  // FUN_005329a0 Cabin_CycleMode: BEEP
  cockpitMode_ += dir < 0 ? -1 : 1;
  if (teamCombat()) {  // 0x82: 1, 2, 3, 4, 6 (5 skipped)
    if (cockpitMode_ == 5) cockpitMode_ = dir < 0 ? 4 : 6;
    if (cockpitMode_ > 6) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 6;
  } else if (combat_) {  // 0x83: 1..4
    if (cockpitMode_ > 4) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 4;
  } else {  // full game: 1..5
    if (cockpitMode_ > 5) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 5;
  }
  if (inCapsule() && (cockpitMode_ == 1 || cockpitMode_ > 3)) cockpitMode_ = 2;  // Player +0x388: only map / radio
  if (cockpitMode_ == 1) flash_.clear();  // FUN_00443250: status redrawn
}

std::vector<World::ScoreRow> World::scoreRows() const {
  std::vector<ScoreRow> r;
  r.push_back({catalog_.text(29), ownKills_, ownDowned_, ownCrashes_, true});  // DAT_0060e864 = text 29 "Du"
  for (int t = 0; t < 4; ++t)  // city +0x120 in SEL_CITY order
    r.push_back({cityNameBySel(t + 1), teamScores_[size_t(t)][0], teamScores_[size_t(t)][1], teamScores_[size_t(t)][2], homeSelId_ == t + 1});
  return r;
}

void World::noteKillNotice(int cause, bool hasShooter, bool shooterIsMe, bool victimIsMe, int shooterTeam) {
  // Net_SendDestroyed FUN_004ab7e0 (asm 0x4ab7e0..0x4abdd9): only the destroyed player's own client counts, at its own
  // destruction (the self-destruction FUN_00460280 goes the same way). The shooter's kills (+0x3D2) come with the
  // player record at the next login (FUN_004a2380) or with a tower kill (0x8D FUN_004a8890); third parties count
  // nothing. Team counters of the city records (DAT_006396fc[city] +0x174 kills, +0x170 downed, +0x178 crashes) only
  // in team combat (DAT_0063971c == 0x82); the server's 0x7E overwrites them every 20 s.
  // **assumption** A226: counted when the server's kill notice of the own destruction arrives (the original counts
  // before sending its exit code; same result, the notice follows at once)
  if (!victimIsMe) return;
  auto team = [&](int t, int k) {
    if (teamCombat() && t >= 1 && t <= 4) ++teamScores_[size_t(t - 1)][size_t(k)];
  };
  if (hasShooter && !shooterIsMe) {
    // branch "from a foreign station" (CX != own station and != 0): own +0x3D0 + 1 (asm 0x4abb50); damage kind 10 ->
    // code 0x0F with both teams +0x178 (asm 0x4aba74 / 0x4aba94), else 0x10 with the own team +0x170 and the
    // shooter's team (his record +0x2BC) +0x174 (asm 0x4abb09 / 0x4abb25)
    ++ownDowned_;
    if (cause == 0x0F) {
      team(homeSelId_, 2);
      team(shooterTeam, 2);
    } else {
      team(homeSelId_, 1);
      team(shooterTeam, 0);
    }
    return;
  }
  switch (cause) {  // own branch (no shooter or the own station)
    case 0x0E: ++ownCrashes_; team(homeSelId_, 2); break;           // default: +0x3D4, team +0x178 (asm 0x4abdbe)
    case 0x12: ++ownCrashes_; break;                                // case 0xC: +0x3D4
    case 0x11: case 0x13: case 0x14: case 0x15: ++ownDowned_; break;  // cases 0xD / 4 / 0x11 / 0x10: +0x3D0
    default: break;
  }
}

// Own addition (**assumption** A33, E): the original has no mouse handling for the Socrates mode buttons - every caller
// of Cabin_CycleMode FUN_005329a0 (asm) is a key command (0x460300 Tab, 0x460310 Ctrl+Tab), the dive start
// FUN_0041e9a0/FUN_005321a0 or the destruction FUN_004be760. Here a click on BUTTG<n> picks mode n by five equal rows.
bool World::cockpitClick(int x, int y) {
  if (view_ != View::Cockpit) return false;
  const Image* b = modeButtons_[0].get();
  if (!b || x < 10 || y < 320 || x >= 10 + b->width || y >= 320 + b->height) return false;
  const int row = (y - 320) * 5 / b->height + 1;
  if (combat_ && row == 5) {
    if (combatFfa_) return true;  // free for all: no fifth mode
    setCockpitMode(6);            // team combat: SCORG5 = scores (mode 6)
  } else {
    setCockpitMode(row);
  }
  return true;
}

// Socrates "Status" (FUN_00443280): every region of the damage silhouette (mask ids = cargo-space slot ids) is
// coloured by the device in that slot: armor layer first, level = damage% / 25. Drawn 1:1 from the display corner
// (display size == reference size at 640x480). Colours are RGB 0..255 converted like FUN_0045c450.
uint16_t World::statusColour(int id) const {
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto byLevel = [&](int pct) {
    const int level = pct / 25;
    return level == 0 ? rgb(0, 0x64, 0) : level == 1 ? rgb(0x4b, 0x4b, 0) : level == 2 ? rgb(0x64, 0x32, 0) : rgb(0x64, 0, 0);
  };
  if (id == 0xff) return rgb(0x32, 0x32, 0x32);
  if (!ship_) return rgb(0x1e, 0x1e, 0x1e);
  const int slot = ship_->slotForMask(id);
  const bool hasArmor = ship_->armor(slot) != nullptr;  // FUN_00443280: armor layer first
  // cargo bays: the cargo items are devices of layer 0 too (goods, magazines, launchers with their damage +0x24)
  const int bay = ship_->bayForMask(id);
  if (bay >= 0 && !hasArmor) {
    const bool cargoItem = player_ && size_t(bay) < player_->cargo.size() && player_->cargo[size_t(bay)] >= 0;
    if (!cargoItem) return rgb(0x1e, 0x1e, 0x1e);
    if (flash_.count(id)) return rgb(0xc8, 0xc8, 0);
    return byLevel(weapons::damagePercent(*player_, catalog_, bay));
  }
  if (slot < 0 || (!ship_->device(slot) && !hasArmor)) return rgb(0x1e, 0x1e, 0x1e);  // empty slot
  if (flash_.count(id)) return rgb(0xc8, 0xc8, 0);
  return byLevel(hasArmor ? ship_->armorPercent(slot) : ship_->damagePercent(slot));
}

void World::drawStatusDisplay(uint16_t* fb) {
  if (!damageMask_ || !ship_) return;
  std::map<int, uint16_t> colour;  // per-region cache (local_200)
  const Image& m = *damageMask_;
  for (int y = 0; y < std::min(dispH_, m.height); ++y)
    for (int x = 0; x < std::min(dispW_, m.width); ++x) {
      const int id = m.pixels8[size_t(y) * m.width + x];
      if (id == 0) continue;
      auto it = colour.find(id);
      const uint16_t c = it != colour.end() ? it->second : (colour[id] = statusColour(id));
      const int sx = dispX_ + x, sy = dispY_ + y;
      if (sx >= 0 && sx < 640 && sy >= 0 && sy < 480) fb[sy * 640 + sx] = c;
    }
}

}  // namespace sarac
