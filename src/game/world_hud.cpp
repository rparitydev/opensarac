// World (game/world.h), target information, the harvest list, sonar and the maps.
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

bool World::hasAlienDecoder() const {  // FUN_00416cf0: an ALIEN_DECODER (type 0x28) anywhere in the cargo
  if (!player_) return false;
  for (int id : player_->cargo)
    if (const CatalogItem* it = catalog_.find(id); it && it->keyword == "ALIEN_DECODER") return true;
  return false;
}

int World::infoAlienLine() const {
  if (hasAlienDecoder()) return -1;
  const std::vector<std::string> l = infoLines();
  return l.size() == 2 && l[0] == catalog_.text(106) ? 1 : -1;
}

std::vector<std::string> World::playerInfoLines() const {
  // FUN_004407c0 (buffer +0x30 empty): +0x30 name (+0x3A0); +0xB0 text 135 "Gegenwärtiger Rang: %s" (FUN_004c51e0 =
  // highest rank with threshold <= points); +0x130 text 153 "Bürger von %s" (home city +0x3C1 != 0) or, outside the
  // combat modes (DAT_0063971c & 0x80 == 0), text 144, then five spaces (DAT_005ade48) and text 136 "Gesammelte
  // Punkte: %i" (+0x3C4); +0x1B0 (FUN_004c5430: threshold of the first rank above the points, below the last one)
  // text 137 "%i Punkte benötigt um %s zu werden" (threshold - points, name of the rank at that threshold)
  auto sub = [](std::string f, const std::string& a, const std::string* b = nullptr) {
    for (const std::string* v : {&a, b}) {
      if (!v) break;
      const size_t p = f.find('%');
      if (p == std::string::npos || p + 1 >= f.size()) break;
      f.replace(p, 2, *v);
    }
    return f;
  };
  const long pts = player_ ? player_->points : 0;
  std::vector<std::string> out;
  out.push_back(playerName_);
  auto rankName = [&](long v) {
    const int r = rankOf(prizes_, v);
    return r >= 0 && r < int(prizes_.ranks.size()) ? prizes_.ranks[size_t(r)].name : std::string();
  };
  out.push_back(sub(catalog_.text(135), rankName(pts)));
  std::string l3 = homeCity_.empty() ? catalog_.text(144) : sub(catalog_.text(153), homeCity_);
  out.push_back(l3 + "     " + sub(catalog_.text(136), std::to_string(pts)));
  if (!prizes_.ranks.empty() && pts < prizes_.ranks.back().points)
    for (const PrizeTable::RankRow& r : prizes_.ranks)
      if (pts < r.points) {
        const std::string need = std::to_string(r.points - pts), name = rankName(r.points);
        out.push_back(sub(catalog_.text(137), need, &name));
        break;
      }
  return out;
}

std::vector<std::string> World::infoLines() const {
  std::vector<std::string> out = targetInfoLines();
  if (out.empty()) out = playerInfoLines();
  return out;
}

// FUN_0043f510 (asm 0x4403fb..0x440425): colour = vtable +0x4C of the target (0 -> FUN_0045c500(0, 200, 0));
// animals (255,255,0); own transport ship (+0x304 = 1) FUN_00551470 -> (0,0,255); a foreign SARAC (vtable 0x595244,
// slot +0x4C = 0x526c50) NetSub_SonarColour FUN_00526c50 - the same colour as on the sonar
uint16_t World::targetBracketColour(int t) const {
  if (t >= kTransportTarget) return 0x001F;
  if (t >= kSaracTarget) {
    for (const RemoteSubs::View& v : remote_)
      if (kSaracTarget + v.station == t) return remoteSonarColour(v);
    return 0x07E0;  // no proxy any more: not drawn anyway (targetPos fails)
  }
  return 0xFFE0;
}

std::vector<std::string> World::targetInfoLines() const {
  std::vector<std::string> out;
  Vec3 tp;
  if (!beam_ && targetCand_ >= kSaracTarget && targetCand_ < kTransportTarget && targetPos(targetCand_, tp)) {
    // FUN_004407c0 target DAT_00643cdc of type 0x4E22 (asm 0x44124c..0x441452): line 0 the name (+0x125; empty ->
    // no target, asm 0x441457); line 1 "%s: %s" text 108 "Rang" + Rank_Name FUN_004c5210(+0x2BF); line 2 (+0x130)
    // text 153 "Bürger von %s" with the city name (+0x2BC > 0, DAT_006396fc[city] + 0x120), else outside free for
    // all (DAT_0063971c != 0x83) text 128 "%s: nicht ausgerichtet" with text 107 "Stadt"; then text 280 "Schaden an
    // der Hülle: %d%%" with 100 - remain (+0x2C4) - in free for all on line 2 (overwriting the city line), else on
    // line 3; last line "%s %d%s" text 64 "Entfernung:" distance / 100 text 60 "m"
    const RemoteSubs::View* rv = nullptr;
    for (const RemoteSubs::View& v : remote_)
      if (kSaracTarget + v.station == targetCand_) rv = &v;
    if (!rv || rv->name.empty()) return out;
    char buf[160];
    out.push_back(rv->name);
    const std::string rank =
        rv->rank >= 0 && size_t(rv->rank) < prizes_.ranks.size() ? prizes_.ranks[size_t(rv->rank)].name : std::string();
    std::snprintf(buf, sizeof buf, "%s: %s", catalog_.text(108).c_str(), rank.c_str());
    out.push_back(buf);
    if (!combatFfa_) {
      if (rv->city > 0) std::snprintf(buf, sizeof buf, catalog_.text(153).c_str(), cityNameBySel(rv->city).c_str());
      else std::snprintf(buf, sizeof buf, catalog_.text(128).c_str(), catalog_.text(107).c_str());
      out.push_back(buf);
    }
    std::snprintf(buf, sizeof buf, catalog_.text(280).c_str(), 100 - rv->remain);
    out.push_back(buf);
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(),
                  fx::length3(int(d.x), int(d.y), int(d.z)) / 100, catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_ && targetCand_ >= kTransportTarget && targetPos(targetCand_, tp)) {
    // FUN_004407c0 type 0x2724 (asm 0x441763): text 256 "Transportschiff", text 295 "Eigentümer: %s" with
    // FUN_00551410 (own ship +0x304 = 1: player name +0x3A0), text 258 "Zielort: %s" with the city +0x2B8, distance
    const Transport* tr = nullptr;
    for (const Transport& x : transports_)
      if (kTransportTarget + x.id == targetCand_) tr = &x;
    char buf[160];
    out.push_back(catalog_.text(256));
    std::snprintf(buf, sizeof buf, catalog_.text(295).c_str(), playerName_.c_str());
    out.push_back(buf);
    std::snprintf(buf, sizeof buf, catalog_.text(258).c_str(), tr ? tr->city.c_str() : "");
    out.push_back(buf);
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(),
                  fx::length3(int(d.x), int(d.y), int(d.z)) / 100, catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_ && targetCand_ >= 0 && targetCand_ < kTransportTarget && animalPos(targetCand_, tp)) {
    // target DAT_00643cdc = an animal (FUN_004407c0, ANIMAL_OBJECT, single animal +0x2C == 0): "%s: %s" Name (138) +
    // name of the catch (FUN_004108f0(FUN_00401a90)), "%s: %i %s" Gewicht (129) kg (344), "%s %d%s" Entfernung (64)
    // m (60). Weight = DAT_00648f84[carcass]+0x10 (placement record FUN_00542120: 4th number of the KLP header line)
    // * carcass +0xC0 (q of the data line); without a placement record the original shows nothing.
    // asm 0x441466..: line 0 "%s" text 154 "Tier" (single, +0x2C == 0) / 155 "Fisch" (school, +0x2C == 1); line 1
    // "%s: %s" text 138 + the name (+0xC) of the catch; single: line 2 "%s: %i %s" text 129, weight, text 344 (only
    // with a placement record, else nothing at all); school: line 2 text 130 "Menge: %d" (+0x3E), line 3 "%s: %i %s"
    // text 131, q (+0xC0) * count, literal "kg"; last line the distance. No catch item (FUN_004108f0 = 0): nothing.
    const Animal& tan = animals_.animals()[size_t(targetCand_)];
    const AnimalType& ty = animals_.types()[size_t(tan.type)];
    const CatalogItem* it = catalog_.find(ty.trupIndex);
    if (!it) return out;
    char buf[160];
    out.push_back(catalog_.text(ty.group ? 155 : 154));
    std::snprintf(buf, sizeof buf, "%s: %s", catalog_.text(138).c_str(), it->name.c_str());
    out.push_back(buf);
    if (ty.group) {
      std::snprintf(buf, sizeof buf, catalog_.text(130).c_str(), tan.count);
      out.push_back(buf);
      std::snprintf(buf, sizeof buf, "%s: %i %s", catalog_.text(131).c_str(), it->q * tan.count, "kg");
      out.push_back(buf);
    } else {
      std::snprintf(buf, sizeof buf, "%s: %i %s", catalog_.text(129).c_str(), it->place[3] * it->q, catalog_.text(344).c_str());
      out.push_back(buf);
    }
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(), int(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / 100),
                  catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_) return out;  // nothing captured (selectors DAT_00643cd8/ccc/cdc all 0) -> player data (infoLines)
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  float best = 1e30f;
  const Spawn* bs = nullptr;
  for (const Spawn& s : sp)  // "captured" = the object under the beam point (DAT_00643cd8, FUN_00537e60(0))
    if (beamCatchable(s)) { bs = &s; break; }
  (void)best;
  if (!bs) return out;
  const CatalogItem& it = *bs->item;
  if (it.artifact != CatalogItem::Artifact::None) {
    // FUN_004407c0 group 10: line 0 text 106 "Ausserirdisches Artefakt", line 1 the artifact name (+0xB4); the display
    // font 1 is the alien font without an ALIEN_DECODER in the cargo (FUN_004724d0 / FUN_00416cf0)
    out.push_back(catalog_.text(106));
    out.push_back(it.artifactName);
    return out;
  }
  // line 0: goods group by type code (vtable +0x20): 0 Mineral 99, 1 Erz 100, 2 Fisch 101, 3 Tier. Ressource 102,
  // 4 Pflanze 103, 5 Nahrung 248, 6 Ausstattung 104, 7 Waffe 197, 8 Kontrolleinheit 215
  int t = 104;
  if (it.kind == "Mineral") t = 99;
  else if (it.kind == "Metal" || it.kind == "MetStone") t = 100;
  else if (it.kind == "SmallFish") t = 101;
  else if (it.kind == "Meat" || it.kind == "Crawling") t = 102;  // LARGE_ANIMAL_CONTAINER (FUN_004116c0 cases 5/7)
  else if (it.kind == "Vegetable") t = 103;
  else if (it.kind == "RefinedFood" || it.kind == "RefinedMaterial") t = 248;
  else if (it.category == GoodsCategory::Weapons) t = 197;
  else if (it.category == GoodsCategory::ControlUnits) t = 215;
  out.push_back(catalog_.text(t));
  out.push_back(it.name);                                  // line 1: name (vtable +0xC)
  char buf[64];
  std::snprintf(buf, sizeof buf, "%ld %s", long(300 * it.w * it.h), catalog_.text(344).c_str());  // "%ld %s" mass +0xAC, "kg"
  out.push_back(buf);
  return out;
}

namespace {
// Goods type code (vtable +0x20; FUN_00417be0/FUN_00417c30): 0 Mineral, 1 Erz, 2 Fisch, 3 Tier. Ressource, 4 Pflanze.
// Mapping from the KLP kind (factory FUN_004116c0, vtable +0x20 of the containers): Vegetable 4, Mineral 0,
// MetStone 1 (METAL_CONTAINER), Meat/Crawling 3 (LARGE_ANIMAL_CONTAINER), SmallFish 2, RefinedFood 5 - confirmed.
int goodsCode(const CatalogItem& it) { return goodsTypeCode(it); }
constexpr int kHarvestCodes[5] = {4, 0, 2, 3, 1};         // FUN_00417be0 order
constexpr int kHarvestTexts[5] = {103, 99, 101, 102, 100};  // Pflanze, Mineral, Fisch, Tier. Ressource, Erz
}  // namespace

// FUN_00441d00: per group a blank entry and a header entry (both 0x8000), then every KLP item of that type code;
// +0x1C0[g] = index of the blank entry.
void World::buildHarvestList() {
  harvestList_.clear();
  for (int g = 0; g < 5; ++g) {
    harvestStart_[g] = int(harvestList_.size());
    harvestList_.push_back(-1);
    harvestList_.push_back(-1);
    for (size_t i = 0; i < catalog_.items.size(); ++i)
      if (goodsCode(catalog_.items[i]) == kHarvestCodes[g]) harvestList_.push_back(int(i));
  }
}

World::PriceList World::harvestPrices() const {
  PriceList p;
  // FUN_004426e0: the list is always drawn (FUN_00441e70); with the chromatograph (slot 0x1C) >= 100 % damaged
  // (FUN_00415ee0 == 0) a warning box with texts 160/162/213 lies over it
  if (ship_ && ship_->damagePercent(0x1c) > 99) p.warning = {catalog_.text(160), catalog_.text(162), catalog_.text(213)};
  p.home = !homeCity_.empty();  // economy[0] != 0 and an affiliation (Player+0x3C1)
  if (!p.home) {
    p.title = catalog_.text(398);
  } else {
    char buf[96];
    std::snprintf(buf, sizeof buf, catalog_.text(168).find("%s") != std::string::npos ? catalog_.text(168).c_str() : "%s",
                  homeCity_.c_str());
    p.title = std::string(buf) + " ";  // "%s Stadtpreise" + " " (0x5ade50); text 345 appended by the drawer if it fits
  }
  p.colSell = catalog_.text(169);  // "Wir verkaufen" = our buy price
  p.colBuy = catalog_.text(170);   // "Wir kaufen"   = our sell price
  p.unit = catalog_.text(345);     // "je 100 kg"
  const size_t n = harvestList_.size();
  for (size_t k = 0; k < n; ++k) {
    const int e = harvestList_[k];
    if (e < 0) {
      // FUN_00441e70: an 0x8000 entry followed by an item is the header of the group whose start + 1 it is
      PriceRow r;
      if (k + 1 < n && harvestList_[k + 1] >= 0)
        for (int g = 0; g < 5; ++g)
          if (int(k) == harvestStart_[g] + 1) { r.name = catalog_.text(kHarvestTexts[g]); r.header = true; }
      r.blank = !r.header;
      p.rows.push_back(r);
      continue;
    }
    const CatalogItem& it = catalog_.items[size_t(e)];
    const int per = 3 * it.w * it.h;  // capacity / 100 (FUN_00441e70 divides by vtable +0x244 / 100)
    // price mode FUN_004300b0 (FUN_00441e70 calls it): 0 when home +0x3C1 == FUN_004bff40(), which at sea
    // (DAT_005dbd44 == 0) returns +0x3CE; offline every writer sets +0x3CE = +0x3C1 -> mode 0, no surcharge
    p.rows.push_back({it.name, buyPrice(it, false) / per, sellPrice(it) / per, false, false});
  }
  return p;
}

std::vector<int> World::harvestWindow(int rows) {
  harvestVisible_ = std::max(1, rows);  // +0x1E4 (computed from the display height in FUN_00441e70)
  std::vector<int> out;
  const int n = int(harvestList_.size());
  if (n == 0) return out;
  for (int i = 0; i < harvestVisible_; ++i) out.push_back((harvestTop_ + i) % n);  // circular list
  if (harvestCursor_ > harvestVisible_ - 1) harvestCursor_ = harvestVisible_ - 1;
  return out;
}

// FUN_00442600 (-1) / FUN_00442660 (+1)
void World::harvestStep(int dir) {
  const int n = int(harvestList_.size());
  if (n == 0) return;
  playOwn(Sfx::Beep, 0.5f);  // FUN_00442600 / FUN_00442660: BEEP
  if (dir < 0) {
    if (--harvestCursor_ < 0) {
      harvestCursor_ = 0;
      if (--harvestTop_ < 0) harvestTop_ = n - 1;
    }
  } else if (++harvestCursor_ > harvestVisible_ - 1) {
    harvestCursor_ = harvestVisible_ - 1;
    if (++harvestTop_ > n - 1) harvestTop_ -= n;
  }
}

// FUN_00460600 (-1) / FUN_00460620 (+1): jump to the previous/next group, cursor on its header row
void World::harvestGroupStep(int dir) {
  if (dir < 0) harvestGroup_ = harvestGroup_ == 0 ? 4 : harvestGroup_ - 1;
  else harvestGroup_ = harvestGroup_ < 4 ? harvestGroup_ + 1 : 0;
  harvestCursor_ = 1;
  harvestTop_ = harvestStart_[harvestGroup_];
}

// FUN_00460580 / FUN_004605c0: first press steps at once, then every 201 ms while held (accumulator
// DAT_0063518c / DAT_00635190 >= 0xC9); only in mode 5.
void World::setHarvestHeld(int dir, bool down) {
  if (down) {
    harvestHeld_ = dir;
    harvestHoldMs_ = 0;
    if (cockpitMode_ == 5) harvestStep(dir);
  } else if (harvestHeld_ == dir) {
    harvestHeld_ = 0;
  }
}

int World::harvestSelectedId() const {  // FUN_004429f0: id (+0x34) of the selected KLP goods, 0 on blank/header
  const int n = int(harvestList_.size());
  if (n == 0) return 0;
  const int e = harvestList_[size_t((harvestTop_ + harvestCursor_) % n)];
  if (e < 0) return 0;
  const CatalogItem& it = catalog_.items[size_t(e)];
  return organic(it) ? it.id : 0;
}

int World::harvestSelectedCode() const {  // FUN_00442a50: type code of the selected row (header -> next item)
  const int n = int(harvestList_.size());
  if (n == 0) return 0xc;
  int k = (harvestTop_ + harvestCursor_) % n;
  if (harvestList_[size_t(k)] < 0) {
    if (harvestList_[size_t((k + 1) % n)] < 0) return 0xc;
    k = (k + 1) % n;
  }
  return goodsCode(catalog_.items[size_t(harvestList_[size_t(k)])]);
}

bool World::reliefActive() const {
  // FUN_004be720: no capsule (+0x388), no silent running (+0x270), not dormant, energy
  return sonarRelief_ && !inCapsule() && !(player_ && player_->capsule) && !silentRunning_ && !dormantRunning() &&
         !(ship_ && life_.outOfEnergy(*ship_));
}

World::Sensor World::sensorValues() const {  // FUN_004bfab0 / FUN_00415a10 (game/sensor_rules.h, shared with the server)
  return sensorValuesOf(sub_.shipClass(), silentRunning_, sub_.throttlePercent(), reliefActive(), ship_);
}

int World::sensorRange() const { return std::clamp(sensorValues().sensitivity, 25, 150) * 500; }

void World::cycleSonarRange() {  // FUN_0043bc50(0)
  sonarRange_ = sonarRange_ < 100000 ? sonarRange_ * 2 : 25000;
  sonarLast_ = -1e9;
}

void World::cycleSonarView() {  // FUN_004bef00
  if (sonarCircles_) {
    sonarCircles_ = false;
  } else {
    sonarCircles_ = true;
    sonarRelief_ = !sonarRelief_;
  }
  sonarLast_ = -1e9;
}

// FUN_0054d670 (one picture every > 0x200 ms, FUN_0043ba80). Integer re-implementation, see docs/gameplay/16_cockpit_hud_sonar.md.
void World::renderSonar() {
  const int w = sonW_, h = sonH_;
  sonarPix_.assign(size_t(w) * size_t(h), 0);
  sonarTexts_.clear();
  remoteOnSonar_ = 0;
  if (!terrain_ || w < 8 || h < 8) return;
  const Terrain& t = *terrain_;
  auto rgb = [](int r, int g, int b) {
    return uint16_t(((std::min(r, 255) & 0xf8) << 8) | ((std::min(g, 255) & 0xfc) << 3) | (std::min(b, 255) >> 3));
  };
  // palette (FUN_0043b950): 32 steps of (i,i,i) (i,i,i+8) (i,i+8,i+8), i = 8k; entry 0 = (0,0,8)
  uint16_t pal[96];
  for (int k = 0; k < 32; ++k) {
    const int i = 8 * k;
    pal[3 * k] = rgb(i, i, i);
    pal[3 * k + 1] = rgb(i, i, i + 8);
    pal[3 * k + 2] = rgb(i, i + 8, i + 8);
  }
  pal[0] = rgb(0, 0, 8);
  constexpr int kBase = 0x2e;  // +0x3C
  auto palIdx = [](int v) { return v < 0 ? 0 : v > 0x5c ? 0x5c : v; };
  const int hw = (w + 3) >> 1, hh = (h + 3) >> 1, half = std::max(hw, hh);
  const int range = sonarRange_;
  // heading Player+0x80/+0x88, horizontal part renormalised to 1024 (FUN_00553290(10)); < 10 -> (0, 1024)
  int dx = int(std::lround(std::sin(sub_.yaw) * 1024.0)), dz = int(std::lround(std::cos(sub_.yaw) * 1024.0));
  if (std::abs(dx) + std::abs(dz) < 10) { dx = 0; dz = 1024; }
  const int sx = (dx * range / half) >> 10, sz = (dz * range / half) >> 10;  // world units per pixel
  const long long s2 = (long long)sx * sx + (long long)sz * sz;
  if (s2 == 0) return;
  const int px = int(std::lround(sub_.pos.x)), py = int(std::lround(sub_.pos.y)), pz = int(std::lround(sub_.pos.z));
  const int S = 12;  // cell shift (Terrain +0x14), cell = 4096
  int hs = 0;
  while ((1 << hs) < t.heightScale) ++hs;  // Terrain +0x1C: raw height << hs = world height (7)
  const int mx = t.width - 1, mz = t.depth - 1, offX = t.width / 2, offZ = t.depth / 2;
  auto H = [&](int row, int col) { return int(t.a[size_t(row & mz) * size_t(t.width) + size_t(col & mx)] & 0xfff); };
  const int yRef = py << (S - hs);
  // relative height buffer (2hw x 2hh): B = (terrain - player y) << (S - hs), triangle interpolation as the original
  const int bw = 2 * hw, bh = 2 * hh;
  std::vector<int> B(size_t(bw) * size_t(bh));
  {
    int rowX = px + sx * hh, rowZ = pz + sx * hw + sz * hh;
    for (int j = 0; j < bh; ++j) {
      int x = rowX - sz * hw, z = rowZ;
      for (int i = 0; i < bw; ++i) {
        const int cx = x >> S, cz1 = (z >> S) + 1;
        const int col = cx + offX, row = offZ - cz1;
        const int h00 = H(row, col), h01 = H(row, col + 1), h10 = H(row + 1, col), h11 = H(row + 1, col + 1);
        const int fx = x - (cx << S), fz = z - (cz1 << S);
        B[size_t(j) * bw + i] = (fx - (1 << S) < fz) ? (h01 - h00) * fx - (h10 - h00) * fz + (h00 << S) - yRef
                                                     : (fx - (1 << S)) * (h11 - h10) - (h11 - h01) * fz + (h01 << S) - yRef;
        x += sz;
        z -= sx;
      }
      rowX -= sx;
      rowZ -= sz;
    }
  }
  const int r = range / 50000;
  const int sh = r - hs + 8 + S;
  auto put = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < w && y < h) sonarPix_[size_t(y) * w + x] = c;
  };
  if (reliefActive()) {  // FUN_004be720 != 0
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const int c = B[size_t(y + 1) * bw + x + 1] >> sh, d = (B[size_t(y + 2) * bw + x + 2] >> sh) - (B[size_t(y) * bw + x] >> sh);
        sonarPix_[size_t(y) * w + x] = pal[palIdx(kBase + c + d * 4)];
      }
  }
  // static objects (DAT_00643bfc, types 3/4, |dx|+|dz| <= 150000, box > 500 x 500): FUN_0054ee50 stamps the box
  // footprint (256-unit steps) with the colour of its top height into the picture and the height buffer.
  // owner markers (FUN_00533600 -> FUN_0054ee50 0x54f082..): refinery main object = square 5x5 (free (8,8,8), own
  // blue, else the city colour FUN_004223b0), torpedo platform with a tower = plus (only with an owner), outpost
  // platform with a control box = plus in the box city's colour, outpost building = double frame 7x7 (owner city)
  std::unordered_map<int, std::pair<int, uint16_t>> marks;
  {
    auto cityColour = [&](int sel) { return cityColour565(sel); };
    const auto& refs = refineries_.refineries;
    for (size_t r = 0; r < refs.size(); ++r) {
      const Refinery& rf = refs[r];
      const int owner = rf.state == 1 ? homeSelId_ : (rf.state == 2 || rf.state == 3) ? rf.ownerCity : -1;  // FUN_00517520
      const uint16_t col = owner == -1 ? rgb(8, 8, 8) : rf.state == 1 ? rgb(0, 0, 0xff) : cityColour(owner);
      if (r < refineryMainInst_.size()) marks[refineryMainInst_[r]] = {2, col};
      if (owner != -1 && r < refineryPlaceInst_.size())
        for (size_t k = 0; k < rf.places.size() && k < refineryPlaceInst_[r].size(); ++k)
          if (rf.places[k].torpedo && rf.places[k].level > 0) marks[refineryPlaceInst_[r][k]] = {1, col};  // +0x4C
    }
    for (size_t i = 0; i < outposts_.size(); ++i) {
      const Outpost& o = outposts_[i];
      if (i < outpostPlatformInst_.size())
        for (size_t k = 0; k < o.platforms.size() && k < outpostPlatformInst_[i].size(); ++k)
          if (o.platforms[k].box != 0) marks[outpostPlatformInst_[i][k]] = {1, cityColour(o.platforms[k].box)};
      if (i < outpostBuildingInst_.size())
        if (const int own = sarac::outpostOwner(o); own != 0) marks[outpostBuildingInst_[i]] = {3, cityColour(own)};
    }
  }
  for (const Instance& in : instances_) {
    const ObModel& ob = in.model->ob;
    const int ox = int(std::lround(in.pos.x)), oz = int(std::lround(in.pos.z)), oy = int(std::lround(in.pos.y));
    const int ddx = px - ox, ddz = pz - oz;
    if (std::abs(ddx) + std::abs(ddz) >= 0x249f1) continue;
    const auto mk = marks.find(int(&in - instances_.data()));
    const bool big = ob.maxX - ob.minX > 500 && ob.maxZ - ob.minZ > 500;
    if (!big && mk == marks.end()) continue;
    const int top = ob.maxY + oy - py;
    const uint16_t col = pal[palIdx((top >> (r + 8)) + kBase)];
    const int stamp = top << (S - hs);
    // FUN_0054ee50 computes in 32 bit (imul / idiv, wrapping like the original, e.g. at the 1000 m range)
    auto mul = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) * uint32_t(y)); };
    auto add = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) + uint32_t(y)); };
    auto sub = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) - uint32_t(y)); };
    auto div = [](int32_t x, int32_t y) { return (x == INT32_MIN && y == -1) ? x : x / y; };
    const int32_t s2i = int32_t(s2);
    const int32_t cxl = div(sub(mul(sx, ddz), mul(sz, ddx)), s2i) + hw;
    const int32_t cyl = div(add(mul(sx, ddx), mul(sz, ddz)), s2i) + hh;
    const float dirX = in.full ? in.az.x : in.m02, dirZ = in.full ? in.az.z : in.m22;  // object +0x80/+0x88
    const int32_t odx = int32_t(std::lround(dirX * 1024.0f)), odz = int32_t(std::lround(dirZ * 1024.0f));
    const int32_t a6 = div(mul(add(mul(odx, sx), mul(odz, sz)), 0x400), s2i);
    const int32_t a7 = div(mul(sub(mul(odz, sx), mul(odx, sz)), 0x400), s2i);
    for (int a = ob.minX >> 8; big && a <= ob.maxX >> 8; ++a)
      for (int b = ob.minZ >> 8; b <= ob.maxZ >> 8; ++b) {
        const int32_t qx = add(sub(mul(a7, b), mul(a6, a)) >> 12, cxl), qy = add(add(mul(a6, b), mul(a7, a)) >> 12, cyl);
        if (qx <= 0 || qx >= w || qy <= 0 || qy >= h) continue;
        if (reliefActive()) put(int(qx), int(qy), col);
        B[size_t(qy) * bw + size_t(qx)] = stamp;  // line-of-sight buffer of the moving objects
      }
    if (mk == marks.end()) continue;
    const int mx = int(cxl), my = int(cyl);
    const uint16_t mc = mk->second.second;
    switch (mk->second.first) {  // FUN_0057668c (picture only)
      case 1:
        if (1 < mx && mx <= w - 2 && 1 < my && my <= h - 2) {
          put(mx, my, mc); put(mx - 1, my, mc); put(mx + 1, my, mc); put(mx, my - 1, mc); put(mx, my + 1, mc);
        }
        break;
      case 2:
        if (2 < mx && mx <= w - 3 && 2 < my && my <= h - 3) {
          for (int i = mx - 2; i <= mx + 2; ++i) { put(i, my - 2, mc); put(i, my + 2, mc); }
          for (int j = my - 1; j <= my + 1; ++j) { put(mx - 2, j, mc); put(mx + 2, j, mc); }
        }
        break;
      default:
        if (3 < mx && mx <= w - 4 && 3 < my && my <= h - 4) {
          for (int i = mx - 3; i <= mx + 3; ++i) { put(i, my - 3, mc); put(i, my - 2, mc); put(i, my + 2, mc); put(i, my + 3, mc); }
          for (int j = my - 1; j <= my + 1; ++j) { put(mx - 3, j, mc); put(mx - 2, j, mc); put(mx + 2, j, mc); put(mx + 3, j, mc); }
        }
        break;
    }
  }
  int selId = -1, selCode = -1;
  if (sonarRelief_ && (!ship_ || ship_->damagePercent(0x1c) <= 99)) {  // FUN_00415ee0 > 0
    selId = harvestSelectedId();
    selCode = harvestSelectedCode();
  }
  const uint16_t cyan = rgb(0, 0xff, 0xff);
  // moving objects DAT_006439b8 (FUN_0054d670 0x54dd30..): here the animals (type 0x2719, colour vtable +0x4C =
  // (255,255,0) FUN_00403370). Beyond 50000 cm a line-of-sight test through the height buffer; fish whose catch
  // matches the Ernte selection (FUN_00401a90 = carcass id / group) get a rounded frame. Dot = 2x2 at (x, y)
  // (FUN_005766b0)
  {
    const uint16_t yellow = rgb(0xff, 0xff, 0);
    // vtable +0x58 (animals; MAAT FUN_00470db0): only within the sensor range (3D distance FUN_0054d600)
    const long long sens = sensorRange();
    // position on the sonar and the line-of-sight test beyond 50000 cm (FUN_00576028) through the height buffer
    // FUN_0054d600: 3D distance with the world wrapped in x (DAT_00644f7c) and z (DAT_006494c0); the picture
    // position uses the same wrapped differences (0x54dd8d..)
    const int worldW = terrain_ ? int(terrain_->width * terrain_->cellSize) : 0;
    const int worldD = terrain_ ? int(terrain_->depth * terrain_->cellSize) : 0;
    auto wrap = [](int d, int size) {
      if (size <= 0) return d;
      if (size / 2 < d) return d - size;
      if (d < -(size / 2)) return d + size;
      return d;
    };
    auto project = [&](const Vec3& at, int& ix, int& iy, long long limit = -1) {  // limit: own vtable +0x58 range
      const int ax = int(std::lround(at.x)), ay = int(std::lround(at.y)), az = int(std::lround(at.z));
      const int ddx = wrap(px - ax, worldW), ddz = wrap(pz - az, worldD);
      if (fx::length3(ddx, py - ay, ddz) > (limit >= 0 ? limit : sens)) return false;
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx < 2 || qx >= w - 1 || qy < 2 || qy >= h - 1) return false;
      if ((long long)ddx * ddx + (long long)ddz * ddz > 50000LL * 50000LL) {
        const int steps = int(std::max(std::abs(qx - hw), std::abs(qy - hh)));
        const long long target = ((long long)ay << (S - hs)) - yRef;
        for (int k = 1; k < steps; ++k) {
          const int bx = int(hw + 1 + (qx - hw) * k / steps), by = int(hh + 1 + (qy - hh) * k / steps);
          if (bx < 0 || by < 0 || bx >= bw || by >= bh) continue;
          if (B[size_t(by) * bw + size_t(bx)] > target * k / steps) return false;
        }
      }
      ix = int(qx);
      iy = int(qy);
      return true;
    };
    // police boats (type 0x271E): active ones, not during the first DAT_005b75a0 = 2000 ms of a new boat (state 4);
    // colour vtable +0x4C = FUN_0046d6f0: attacker bit (+0x350) red, home city (+0x3C1) blue, war (FUN_004c3760, none
    // in the single player) or expelled (+0x3CF, FUN_004bfcb0) red, otherwise green (Player +0x3F4 has no reader)
    for (const PoliceBoat& b : police_.boats()) {
      if (!b.active || (b.state == 4 && clockMs_ - b.stateStartMs < 2000.0)) continue;
      int ix, iy;
      if (!project(b.pos, ix, iy)) continue;
      const bool banned = player_ && ((player_->banned >> b.city) & 1);
      const uint16_t col = attacker_[size_t(b.city)] ? rgb(0xff, 0, 0)
                           : homeSelId_ == b.city + 1 ? rgb(0, 0, 0xff)
                           : banned || atWar(homeSelId_, b.city + 1) ? rgb(0xff, 0, 0) : rgb(0, 0xff, 0);
      for (int yy = 0; yy < 2; ++yy)
        for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
    }
    // foreign SARACs (type 0x4E22): vtable +0x58 NetworkPlayer_VisibleToPlayer FUN_00528af0 - not at all with +0x270
    // (the proxy is an escape capsule, OtherSarac_Ctor parameter 3) or +0x278 (its status bit +0x400: sonar artifact),
    // else 3D distance <= clamp(own sensitivity * its noise / 100, 25, 150) * 500; colour vtable +0x4C
    {
      const int sensVal = sensorValues().sensitivity;
      for (const RemoteSubs::View& v : remote_) {
        if (v.capsule || v.quiet) continue;
        const int reach = std::clamp(sensVal * v.noise / 100, 25, 150) * 500;
        int ix, iy;
        if (!project(v.pos, ix, iy, reach)) continue;
        const uint16_t col = remoteSonarColour(v);
        // asm 0x54dd50..0x54dd87: a proxy with the blind bit (+0x288, ANTISON) is skipped if its colour is red
        // (Gfx_Rgb(0xFF, 0, 0)) - only hostile SARACs vanish
        if (v.blind && col == rgb(0xff, 0, 0)) continue;
        for (int yy = 0; yy < 2; ++yy)
          for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
        ++remoteOnSonar_;
        // asm 0x54e2db..0x54e342: with the copy bit (+0x280) three more blips in the same colour at pos - offset
        // (x, z; y unchanged), re-entering the picture position at 0x54dda7 - after the range test FUN_00528af0, so
        // only the picture bounds and the line of sight apply
        if (auto g = copyGhosts_.find(v.station); v.copy && g != copyGhosts_.end())
          for (int k = 0; k < 3; ++k) {
            const Vec3 at{v.pos.x - float(g->second[size_t(2 * k)]), v.pos.y, v.pos.z - float(g->second[size_t(2 * k + 1)])};
            if (!project(at, ix, iy, std::numeric_limits<long long>::max())) continue;
            for (int yy = 0; yy < 2; ++yy)
              for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
            ++remoteOnSonar_;
          }
      }
    }
    // projectiles: colour vtable +0x4C = FUN_0052cc30 (255,0,0); torpedoes / harpoons / net package / net
    // FUN_00523310 (sensor range), guided torpedoes FUN_00525440 (only after the release +0x244, 1000 ms), depth
    // charges FUN_00522f50 (not with +0x148); mines and lasers are never shown (vtable +0x58 = FUN_00403260)
    {
      const uint16_t red = rgb(0xff, 0, 0);
      auto dot = [&](const Vec3& at) {
        int ix, iy;
        if (!project(at, ix, iy)) return;
        for (int yy = 0; yy < 2; ++yy)
          for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, red);
      };
      for (const Torpedo& t : torpedoes_)
        if (!((t.target >= 0 || t.police >= 0) && t.ageMs < 1000)) dot(t.pos);
      if (net_) dot(net_->pos);
      for (const Mine& m : mines_)
        if (m.kind == 2 && !m.fixed && !m.stealth && !netMines_) dot(m.pos);
      for (const auto& [id, sm] : serverMines_)  // FUN_00522f50 for every depth charge, the foreign ones too
        if (sm.kind == 2 && !sm.fixed && !sm.stealth) dot(sm.pos);
      for (const WeaponCopy& c : weaponCopies_)  // copies of foreign weapons are movers like the own ones
        if (!c.hidden) dot(c.pos);
    }
    for (const AnimalPos& ap : animalsNear(float(range) * 1.5f)) {
      int ix, iy;
      if (!project(ap.pos, ix, iy)) continue;
      const AnimalType& ty = animals_.types()[size_t(animals_.animals()[size_t(ap.index)].type)];
      bool frame = false;
      if (selId >= 1) frame = ty.trupIndex == selId;
      else if (selId == 0)
        if (const CatalogItem* c = catalog_.find(ty.trupIndex)) frame = goodsCode(*c) == selCode;
      if (frame && ix > 2 && ix < w - 4 && iy > 2 && iy < h - 4) {  // asm 0x54e156: rounded frame, colour (0,255,255)
        for (int i = 0; i < 2; ++i) {
          put(ix + i, iy - 2, cyan); put(ix + i, iy + 3, cyan);  // FUN_00465570 rows y-2 / y+3, x..x+1
          put(ix - 2, iy + i, cyan); put(ix + 3, iy + i, cyan);  // FUN_00465470 columns x-2 / x+3, y..y+1
        }
        put(ix - 1, iy - 1, cyan); put(ix + 2, iy - 1, cyan);  // FUN_0057668c corners
        put(ix - 1, iy + 2, cyan); put(ix + 2, iy + 2, cyan);
      }
      for (int yy = 0; yy < 2; ++yy)  // FUN_005766b0(x, y): 2x2 at x..x+1, y..y+1
        for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, yellow);
    }
  }
  // resources in the 7x7 cells around the player: marked (0,255,255) if they match the Ernte selection and the
  // chromatograph works; artifacts (id > 0x9F) within 5000 disturb the picture (+0x48).
  long long nearest = 20000;
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  for (const Spawn& s : sp) {
    const int ac = s.item->id;
    bool mark = false;
    if (selId >= 1) {
      mark = ac == selId || (selCode == 1 && ac == selId - 30);
    } else if (selId == 0) {
      mark = goodsCode(*s.item) == selCode;
      if (!mark && selCode == 1)
        if (const CatalogItem* refined = catalog_.find(ac + 30)) mark = goodsCode(*refined) == 1;
    }
    if (mark) {
      const int ddx = px - int(std::lround(s.pos.x)), ddz = pz - int(std::lround(s.pos.z));
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx > 1 && qx < w - 1 && qy > 1 && qy < h - 1) put(int(qx), int(qy), cyan);
    }
    if (ac > 0x9f) {
      const Vec3 d = s.pos - sub_.pos;
      nearest = std::min(nearest, (long long)std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));  // FUN_0054d600
    }
  }
  nearest = std::max(nearest, 625LL);
  const int q = int(5000 / nearest);
  sonarNoise_ = q == 0 ? 0 : q * 4 + 1;
  // own position: red cross +-2 at the picture centre
  const uint16_t red = rgb(0xff, 0, 0);
  for (int i = -2; i <= 2; ++i) { put(hw, hh + i, red); put(hw + i, hh, red); }
  // range circles (Player +0x280, FUN_0054ec20): two radii per range, (0,150,0), label "%d" metres in (0,255,0)
  const uint16_t green = rgb(0, 0xff, 0);
  if (sonarCircles_) {
    const int r1 = range <= 25000 ? 10000 : range <= 50000 ? 20000 : 40000;
    const int len = int(std::sqrt(double(s2)));
    for (int R : {r1, 2 * r1}) {
      const int rp = int((long long)len * R / s2);
      if (rp >= hw || rp >= hh) continue;
      const uint16_t cc = rgb(0, 0x96, 0);
      int lx = 0, ly = 0;
      for (int k = 1; k < 0x3ff; ++k) {  // quarter circle, 4096 = 360 deg (FUN_004c5900 / FUN_004c58b0)
        const double a = k * 2.0 * 3.14159265358979 / 4096.0;
        const int x = int(std::sin(a) * 1024.0) * rp >> 10, y = int(std::cos(a) * 1024.0) * rp >> 10;
        if (x == lx && y == ly) continue;
        if (x > 8) { put(hw + x, hh - y, cc); put(hw - x, hh - y, cc); }  // gap at the top for the label
        put(hw + x, hh + y, cc);
        put(hw - x, hh + y, cc);
        lx = x;
        ly = y;
      }
      sonarTexts_.push_back({sonX_ + hw, sonY_ + hh - rp - 1, std::to_string(R / 100), green, true});
    }
  }
  // map square of the player (FUN_0054f3a0): "%c%d%d" at (7, h - 13)
  sonarTexts_.push_back({sonX_ + 7, sonY_ + h - 13, mapSquare(float(px), float(pz)), green, false});
  // autopilot target (+0x30C, +0x314..+0x31C): cross (0,255,0) when |dx|+|dz| <= 150000 and |dy| <= 100000, distance
  // "%6ld" m at (w/2 - 30, h - 10) (FUN_0054d670 asm 0x54eb86: FUN_00465470 x, y-2..y+2 / FUN_00465570 x-2..x+2, y)
  if (navSet_ && terrain_) {
    const int tx = int(navX_), tz = int(navZ_);
    const int ty = int(groundHeight(navX_, navZ_)) + navHeightM_ * 100;
    const int ddx = px - tx, ddz = pz - tz;
    if (std::abs(ddx) + std::abs(ddz) < 0x249f1 && std::abs(ty - py) < 0x186a1) {
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx > 2 && qx < w - 2 && qy > 2 && qy < h - 2) {
        for (int i = -2; i <= 2; ++i) { put(int(qx) + i, int(qy), green); put(int(qx), int(qy) + i, green); }
        const int dist = fx::length3(-ddx, ty - py, -ddz);  // FUN_00575e72, / 100 towards zero
        char buf[16];
        std::snprintf(buf, sizeof buf, "%6ld", long(dist / 100));
        sonarTexts_.push_back({sonX_ + w / 2 - 30, sonY_ + h - 10, buf, green, false});
      }
    }
  }
  if (sonarTextRenderer_)  // the texts are part of the picture (FUN_0054d670) and are shifted with it
    for (const SonarText& t : sonarTexts_)
      sonarTextRenderer_(sonarPix_, w, h, t.x - sonX_, t.y - sonY_, t.text, t.color, t.centred);
}

// FUN_0043ba80: blit the last picture; with artifact disturbance (+0x48 > 0) rows 1..h-2 are shifted by
// (sin(3t + 32 row) * noise >> 12) + random(-k, k), k = (noise - 2) / 8 + 1 (sine table 1024 = 360 deg, +-1024).
void World::drawMiniSonar(uint16_t* fb) { drawMiniSonarAt(fb, 535, 375, 100, 100); }

void World::drawMiniSonarAt(uint16_t* fb, int x, int y, int w, int h) {
  // swap the cockpit sonar state with the mini view's own picture, draw, swap back
  std::swap(sonarPix_, miniPix_);
  std::swap(sonarTexts_, miniTexts_);
  std::swap(sonarLast_, miniLast_);
  const int ox = sonX_, oy = sonY_, ow = sonW_, oh = sonH_;
  if (miniRect_ != std::array<int, 4>{x, y, w, h}) {  // moved into / out of a dialog widget: new picture at once
    miniRect_ = {x, y, w, h};
    sonarLast_ = clockMs_ - 0x201;
  }
  sonX_ = x; sonY_ = y; sonW_ = w; sonH_ = h;
  drawSonar(fb);
  sonX_ = ox; sonY_ = oy; sonW_ = ow; sonH_ = oh;
  std::swap(sonarPix_, miniPix_);
  std::swap(sonarTexts_, miniTexts_);
  std::swap(sonarLast_, miniLast_);
}

void World::drawSonar(uint16_t* fb) {
  if (clockMs_ - sonarLast_ > 0x200) {
    renderSonar();
    sonarLast_ = clockMs_;
  }
  const int w = sonW_, h = sonH_;
  if (sonarPix_.size() != size_t(w) * size_t(h)) return;
  const int n = int(sonarPix_.size());
  const int k = (sonarNoise_ - 2) / 8 + 1;  // cdq / and 7 / sar 3: towards zero
  for (int y = 0; y < h; ++y) {
    int off = 0;
    if (sonarNoise_ > 0 && y > 0 && y < h - 1) {
      // FUN_0047b0e0(3t + 32y) = round(1024 sin(a * 2pi / 1024)) (table, by formula); * noise / 4096 towards zero;
      // FUN_0047b1f0(-k, k) = rand() % (2k + 1) - k with MSVC rand (global state seeded from the system timer
      // FUN_0047b230 and reseeded elsewhere - not reproducible in the original either; own state here)
      const int a = int((uint32_t(clockMs_) * 3u + uint32_t(32 * y)) & 0x3ffu);
      const int sn = int(std::lround(1024.0 * std::sin(double(a) * 2.0 * 3.14159265358979323846 / 1024.0)));
      sonarRng_ = sonarRng_ * 0x343fdu + 0x269ec3u;
      const int rnd = int((sonarRng_ >> 16) & 0x7fffu);
      off = sn * sonarNoise_ / 4096 + rnd % (2 * k + 1) - k;
    }
    for (int x = 0; x < w; ++x) {
      const int src = std::clamp(y * w + x + off, 0, n - 1);  // the original reads across row ends
      const int sxp = sonX_ + x, syp = sonY_ + y;
      if (sxp >= 0 && sxp < 640 && syp >= 0 && syp < 480) fb[syp * 640 + sxp] = sonarPix_[size_t(src)];
    }
  }
}

// FUN_00443e40: map section centred on the player, wrapping like the world (torus), city markers, player cross and
// a 32 px heading line. Map pixel = cell * mapSize / 1024 (cells from FUN_00443be0/FUN_00443c60).
void World::drawMapDisplay(uint16_t* fb) {
  if (!gameMap_ || !terrain_) return;
  const Image& m = *gameMap_;
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto col = [&](float wx) { return (int(std::floor(wx / 4096.0f)) + 512) & 1023; };   // +0x4C offset, +0x30 mask
  auto row = [&](float wz) { return (512 - int(std::floor(wz / 4096.0f)) - 1) & 1023; };  // +0x50 - z - 1
  const int pcx = col(sub_.pos.x) * m.width / 1024, pcy = row(sub_.pos.z) * m.height / 1024;
  for (int y = 0; y < dispH_; ++y)
    for (int x = 0; x < dispW_; ++x) {
      const int mx = ((pcx - dispW_ / 2 + x) % m.width + m.width) % m.width;
      const int my = ((pcy - dispH_ / 2 + y) % m.height + m.height) % m.height;
      fb[(dispY_ + y) * 640 + dispX_ + x] = m.pixels16[size_t(my) * m.width + mx];
    }
  auto rel = [&](int v, int centre, int size) {  // wrap the difference into [-size/2, size/2]
    int d = v - centre;
    if (d > size / 2) d -= size;
    if (d < -size / 2) d += size;
    return d;
  };
  auto plot = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < dispW_ && y < dispH_) fb[(dispY_ + y) * 640 + dispX_ + x] = c;
  };
  // cities (DAT_00639700, FUN_00443e40): colour FUN_004223b0 (own +0x3C1 blue, banned (FUN_004bfcb0, +0x3CF bit) or
  // at war red, otherwise green); only drawn when not green (compared with FUN_0045c500(0,255,0)), as the 11x11
  // ellipse FUN_00443ce0(x, y, 11, 11, 1): for angles 1..0x3FE the four points (x +- sin(a)*rx >> 10, y +- cos(a)*ry
  // >> 10), rx = ry = 5, sin/cos from the EXE table 0x5C7B04 (trunc(1024*cos), FUN_004c5900/FUN_004c58b0).
  // Position = city +0x10/+0x14 = CI$ MAPX/MAPZ (map pixels; e.g. Gabriel X 481 DX 10 -> (481+5)*450/1024 = 213).
  static const int kSelId[] = {2, 3, 4, 1};
  if (cosTable_.empty()) {
    cosTable_.resize(0x401);
    if (!vfs_.readExe(0x5C7B04, cosTable_.data(), cosTable_.size() * 2))
      for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * 6.283185307179586 / 4096.0));
  }
  auto ellipse = [&](int x, int y, int w, int h, int rings, uint16_t k) {  // FUN_00443ce0 (first quadrant only)
    int ry = h >> 1;
    const int d = (w >> 1) - ry;
    int px = 0, py = 0;
    for (; rings > 0; --rings, --ry)
      for (int a = 1; a < 0x3ff; ++a) {
        const int ex = cosTable_[size_t(0x400 - a)] * (d + ry) >> 10, ey = cosTable_[size_t(a)] * ry >> 10;
        if (ex == px && ey == py) continue;
        plot(x + ex, y - ey, k); plot(x - ex, y - ey, k); plot(x - ex, y + ey, k); plot(x + ex, y + ey, k);
        px = ex; py = ey;
      }
  };
  const int bannedMask = player_ ? player_->banned : 0;
  for (size_t ci = 0; ci < cities_.size() && ci < 4; ++ci) {
    const City& c = cities_[ci];
    const int cx = c.mapX, cy = c.mapZ;
    const int x = rel(cx, pcx, m.width) + dispW_ / 2, y = rel(cy, pcy, m.height) + dispH_ / 2;
    if (x < 6 || x >= dispW_ - 6 || y < 6 || y >= dispH_ - 6) continue;
    const int sel = kSelId[ci];
    const bool own = !homeCity_.empty() && homeSelId_ == sel;
    if (!own && !((bannedMask >> (sel - 1)) & 1)) continue;  // green: not drawn
    ellipse(x, y, 11, 11, 1, own ? rgb(0, 0, 0xff) : rgb(0xff, 0, 0));
  }
  // outposts (DAT_00643964): colour FUN_0045c500(0,0,0) without owner (+8 == 0), else the owner city colour
  // (FUN_004223b0). Marker (asm 0x4443ca): vertical lines x-2/x+2 and horizontal lines y-2/y+2, each from -2..+2
  auto marker = [&](float wx, float wz, uint16_t k) {
    const int x = rel(col(wx) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(wz) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x < 3 || x >= dispW_ - 3 || y < 3 || y >= dispH_ - 3) return;
    for (int i = -2; i <= 2; ++i) { plot(x + i, y - 2, k); plot(x + i, y + 2, k); plot(x - 2, y + i, k); plot(x + 2, y + i, k); }
  };
  for (const Outpost& o : outposts_) {  // owner colour FUN_004223b0 (own blue, expelled red, else green)
    const int own = sarac::outpostOwner(o);
    marker(float(o.x), float(o.z), own == 0 ? rgb(0, 0, 0) : cityColour565(own));
  }
  // own refineries (DAT_0064372c, +0x54 == 1; asm 0x44449e): colour (0,0,255), a 2 px wide cross: vertical lines
  // x and x-1 from y-3..y+2, horizontal lines y and y-1 from x-3..x+2
  for (const Refinery& r : refineries_.refineries) {
    if (r.state != 1) continue;
    const int x = rel(col(float(r.x)) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(float(r.z)) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x < 3 || x >= dispW_ - 3 || y < 3 || y >= dispH_ - 3) continue;
    for (int i = -3; i <= 2; ++i) {
      plot(x, y + i, rgb(0, 0, 0xff)); plot(x - 1, y + i, rgb(0, 0, 0xff));
      plot(x + i, y, rgb(0, 0, 0xff)); plot(x + i, y - 1, rgb(0, 0, 0xff));
    }
  }
  if (player_)  // cameras (DAT_00642a64, FUN_00443e40 0x4442e1): cross +-2 in (255,255,0), only 2 px inside the display
    for (const Player::Camera& c : player_->cameras) {
      const int x = rel(col(c.x) * m.width / 1024, pcx, m.width) + dispW_ / 2;
      const int y = rel(row(c.z) * m.height / 1024, pcy, m.height) + dispH_ / 2;
      if (x < 2 || x >= dispW_ - 2 || y < 2 || y >= dispH_ - 2) continue;
      for (int i = -2; i <= 2; ++i) { plot(x, y + i, rgb(0xff, 0xff, 0)); plot(x + i, y, rgb(0xff, 0xff, 0)); }
    }
  if (autopilot_) {  // autopilot target (+0x30C, +0x314/+0x31C; asm 0x44455d): (0,255,0) cross +-2, 2 px inside
    const int x = rel(col(navX_) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(navZ_) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x >= 2 && x < dispW_ - 2 && y >= 2 && y < dispH_ - 2)
      for (int i = -2; i <= 2; ++i) { plot(x + i, y, rgb(0, 0xff, 0)); plot(x, y + i, rgb(0, 0xff, 0)); }
  }
  // player: red cross +-2 and heading line (dir * 1024 >> 5 = 32 px)
  const uint16_t red = rgb(0xff, 0, 0);
  const int cx = dispW_ / 2, cy = dispH_ / 2;
  for (int i = -2; i <= 2; ++i) { plot(cx + i, cy, red); plot(cx, cy + i, red); }
  const float hx = std::sin(sub_.yaw) * 32.0f, hy = -std::cos(sub_.yaw) * 32.0f;  // map north = -z... (+z = up)
  for (int i = 0; i <= 32; ++i) plot(cx + int(hx * i / 32), cy + int(hy * i / 32), red);
}

// Navigation map (450 x 450 at ox, oy; FUN_004a1220 of the map object DAT_006412d4): cities FUN_004a0eb0 (the four
// player cities as in the cockpit, 11 x 11 ellipse), then vtable 0: FUN_004a1820 adds the navigation point
// (FUN_004a18f0: filled 5 x 5 square in (80,255,180) when set, and a line player -> point in that colour); cameras
// FUN_004a12c0 (+0x28: cross x-2..x+2 / y-2..y+2 in (255,255,0), the selected one (+0x34) over a filled square in +0x30 =
// (255,0,0) on PHOTO, black = none otherwise); outposts FUN_004a1660 (frame x-2..x+2 / y-2..y+2, owner colour);
// own refineries FUN_004a1480 (+0x2E (0,0,255): two-pixel cross -3..+2); player FUN_004a10a0 (red cross +-2 and the
// heading line forward (+0x80, +0x88) normalised >> 5). All marker extents are clamped to the map (0 .. size - 1).
void World::drawNavMap(uint16_t* fb, int ox, int oy, int mode, int selCamera, bool navSet, float navX, float navZ) {
  if (!terrain_) return;
  const int W = 450, H = 450;
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto toMap = [&](float wx, float wz, int& x, int& y) {  // FUN_004a0d00
    const int col = (int(std::floor(wx / 4096.0f)) + 512) & 1023, row = (512 - int(std::floor(wz / 4096.0f)) - 1) & 1023;
    x = col * W / 1024;
    y = row * H / 1024;
  };
  auto plot = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < W && y < H) fb[(oy + y) * 640 + ox + x] = c;
  };
  auto line = [&](int x0, int y0, int x1, int y1, uint16_t c) {  // FUN_00465b30
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
      plot(x0, y0, c);
      if (x0 == x1 && y0 == y1) break;
      const int e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
  };
  auto clampLo = [](int v, int d) { return v < d + 1 ? 0 : v - d; };
  auto clampHi = [](int v, int d, int size) { return v < size - d ? v + d : size - 1; };
  auto inside = [&](int x, int y) { return x >= 0 && x < W && y >= 0 && y < H; };
  if (cosTable_.empty()) {
    cosTable_.resize(0x401);
    if (!vfs_.readExe(0x5C7B04, cosTable_.data(), cosTable_.size() * 2))
      for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * 6.283185307179586 / 4096.0));
  }
  {  // cities (as FUN_00443e40: own blue, banned red, others green = not drawn)
    static const int kSelId[] = {2, 3, 4, 1};
    const int bannedMask = player_ ? player_->banned : 0;
    for (size_t ci = 0; ci < cities_.size() && ci < 4; ++ci) {
      const int sel = kSelId[ci];
      const bool own = !homeCity_.empty() && homeSelId_ == sel;
      if (!own && !((bannedMask >> (sel - 1)) & 1)) continue;
      const uint16_t k = own ? rgb(0, 0, 0xff) : rgb(0xff, 0, 0);
      const int x = cities_[ci].mapX, y = cities_[ci].mapZ;
      int ry = 5, px = 0, py = 0;
      for (int a = 1; a < 0x3ff; ++a) {
        const int ex = cosTable_[size_t(0x400 - a)] * ry >> 10, ey = cosTable_[size_t(a)] * ry >> 10;
        if (ex == px && ey == py) continue;
        plot(x + ex, y - ey, k); plot(x - ex, y - ey, k); plot(x - ex, y + ey, k); plot(x + ex, y + ey, k);
        px = ex; py = ey;
      }
    }
  }
  int pxp, pyp;
  toMap(sub_.pos.x, sub_.pos.z, pxp, pyp);
  if (mode == 1 && navSet) {  // FUN_004a18f0
    int x, y;
    toMap(navX, navZ, x, y);
    const uint16_t k = rgb(0x50, 0xff, 0xb4);
    for (int yy = clampLo(y, 2); yy <= clampHi(y, 2, H); ++yy)
      for (int xx = clampLo(x, 2); xx <= clampHi(x, 2, W); ++xx) plot(xx, yy, k);
    line(pxp, pyp, x, y, k);
  }
  if (player_)  // FUN_004a12c0
    for (size_t i = 0; i < player_->cameras.size(); ++i) {
      int x, y;
      toMap(player_->cameras[i].x, player_->cameras[i].z, x, y);
      if (!inside(x, y)) continue;
      const int x0 = clampLo(x, 2), x1 = clampHi(x, 2, W), y0 = clampLo(y, 2), y1 = clampHi(y, 2, H);
      if (mode == 0 && int(i) == selCamera)  // +0x30 = (255,0,0) on PHOTO; black (= no fill) on the others
        for (int yy = y0; yy <= y1; ++yy)
          for (int xx = x0; xx <= x1; ++xx) plot(xx, yy, rgb(0xff, 0, 0));
      line(x0, y, x1, y, rgb(0xff, 0xff, 0));
      line(x, y0, x, y1, rgb(0xff, 0xff, 0));
    }
  for (const Outpost& o : outposts_) {  // FUN_004a1660: no owner black, else the owner city colour
    int x, y;
    toMap(float(o.x), float(o.z), x, y);
    if (!inside(x, y)) continue;
    const int own = sarac::outpostOwner(o);
    const uint16_t k = own == 0 ? rgb(0, 0, 0) : cityColour565(own);
    const int x0 = clampLo(x, 2), x1 = clampHi(x, 2, W), y0 = clampLo(y, 2), y1 = clampHi(y, 2, H);
    line(x0, y0, x1, y0, k); line(x1, y0, x1, y1, k); line(x0, y1, x1, y1, k); line(x0, y0, x0, y1, k);
  }
  for (const Refinery& r : refineries_.refineries) {  // FUN_004a1480: own refineries (+0x54 == 1)
    if (r.state != 1) continue;
    int x, y;
    toMap(float(r.x), float(r.z), x, y);
    if (!inside(x, y)) continue;
    const uint16_t k = rgb(0, 0, 0xff);
    const int x0 = clampLo(x, 3), x1 = clampHi(x, 2, W), y0 = clampLo(y, 3), y1 = clampHi(y, 2, H);
    line(x0, y, x1, y, k); line(x0, y - 1, x1, y - 1, k); line(x, y0, x, y1, k); line(x - 1, y0, x - 1, y1, k);
  }
  if (inside(pxp, pyp)) {  // FUN_004a10a0
    const uint16_t red = rgb(0xff, 0, 0);
    line(pxp - 2, pyp, pxp + 2, pyp, red);
    line(pxp, pyp - 2, pxp, pyp + 2, red);
    int d[3] = {sub_.fwdRow()[0], 0, sub_.fwdRow()[2]};
    if (fx::length3(d[0], 0, d[2]) > 9) fx::norm1024(d);
    line(pxp, pyp, pxp + (d[0] >> 5), pyp - (d[2] >> 5), red);
  }
}

}  // namespace sarac
