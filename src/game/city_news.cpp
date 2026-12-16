#include "game/city_news.h"

#include <algorithm>
#include <cstdio>

namespace sarac {

namespace {
// the texts take the map square as "%c%i%i" (FUN_0054f3a0 bytes); the square comes ready-made here
std::string withSquare(std::string fmt, const std::string& square) {
  const size_t p = fmt.find("%c%i%i");
  if (p != std::string::npos) fmt.replace(p, 6, square);
  return fmt;
}
std::string fmt1(const std::string& f, const std::string& s) {
  char b[512];
  std::snprintf(b, sizeof b, withSquare(f, "%s").c_str(), s.c_str());
  return b;
}
template <class... A>
std::string fmt(const std::string& f, A... a) {
  char b[512];
  std::snprintf(b, sizeof b, f.c_str(), a...);
  return b;
}
constexpr int64_t kAttackMs = 120000;  // 0x1D4C1: shown while now - time < 120001
}  // namespace

CityNews cityNews(int city, const CityNewsInput& in) {
  CityNews out;
  if (city < 1 || city > 4) return out;
  auto add = [&](const std::string& s) { out.lines.push_back(s); };
  auto recent = [&](int64_t t) { return t != 0 && in.nowMs - t <= kAttackMs; };
  auto newest = [&](int64_t t) { out.newestAttackMs = std::max(out.newestAttackMs, t); };
  // FUN_0041f8a0: city[c] +0x168 + j (= at war with city j + 1) -> 270 "Berge Signalfeuer von %s SARAC - %i Rangpunkte"
  for (int j = 1; j <= 6; ++j)
    if (in.atWar && in.atWar(j, city))
      add(fmt(in.text(270), in.cityName[size_t(j)].c_str(), in.beaconPrize));
  // FUN_0047f2c0: 259 "Wir benötigten %i kg %s." (Japanese: name first)
  for (const auto& m : in.missions)
    if (m.city == city)
      add(in.japanese ? fmt(in.text(259), m.item.c_str(), m.amount) : fmt(in.text(259), m.amount, m.item.c_str()));
  // FUN_0051d140: 392 "Außenposten bei (..) wird angegriffen" for own outposts, then the structure missions 263 + 264 /
  // 261 + 262
  for (const auto& o : in.outposts)
    if (o.owner == city && recent(o.attackedMs)) {
      add(fmt1(in.text(392), o.square));
      newest(o.attackedMs);
    }
  for (const auto& o : in.outposts) {
    if (o.strategicCity == city) {
      add(fmt1(in.text(263), o.square));
      add(fmt(in.text(264), in.strategicPrize));
    }
    if (o.structureCity == city) {
      add(fmt1(in.text(261), o.square));
      add(fmt(in.text(262), in.structurePrize));
    }
  }
  // FUN_00519370: 391 "Raffinerie in (..) wird angegriffen"
  for (const auto& r : in.refineries)
    if (r.city == city && recent(r.attackedMs)) {
      add(fmt1(in.text(391), r.square));
      newest(r.attackedMs);
    }
  // FUN_00552e70: FUN_005526b0 556 "Transportschiff bei (..) wird angegriffen" for all, then FUN_00552790 268
  // "Zerstöre Transport von %s in (..) - %i Rangpunkte" for transports of a city at war with this one
  for (const auto& t : in.transports)
    if (t.city == city && recent(t.attackedMs)) {
      add(fmt1(in.text(556), t.square));
      newest(t.attackedMs);
    }
  for (const auto& t : in.transports)
    if (t.running && t.city >= 1 && t.city <= 6 && in.atWar && in.atWar(t.city, city)) {
      const std::string f = withSquare(in.text(268), "%s");
      add(fmt(f, in.cityName[size_t(t.city)].c_str(), t.square.c_str(), in.transportPrize));
    }
  return out;
}

}  // namespace sarac
