#include "game/points.h"

#include <algorithm>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {

PrizeTable loadPrizes(const Vfs& vfs) {
  PrizeTable t;
  auto lines = loadTextLines(vfs, vfs.local("CITY\\RANKS.TXT"));
  if (!lines) return t;
  for (const std::string& l : *lines) {
    std::istringstream ss(l);
    std::string k;
    if (!(ss >> k)) continue;
    auto ints = [&](int* dst, int n) { for (int i = 0; i < n; ++i) { long v = 0; ss >> v; dst[i] = int(v); } };
    if (k.size() == 6 && k.rfind("Level", 0) == 0 && k[5] >= '1' && k[5] <= '5') ints(t.level[size_t(k[5] - '1')].data(), 4);
    else if (k == "Maat") ints(t.maat.data(), 2);             // exact compare: the rank "Maat_" is no prize line
    else if (k == "BeaconPrize") ints(&t.beacon, 1);
    else if (k == "Transport") ints(t.transport.data(), 3);
    else if (k == "RemoteStructure") ints(t.remote.data(), 8);
    else if (k == "MissionMaterial") ints(&t.missionMaterial, 1);
    else if (k == "AnimalKill") ints(t.animalKill.data(), 6);
    else if (k == "FishInNet") ints(&t.fishInNet, 1);
    else {  // any other line is the next rank (FUN_004c4d00 has no limit check; RANKS.GX$ holds 13)
      PrizeTable::RankRow r;
      for (char& c : k) if (c == '_') c = ' ';  // FUN_004c4d00: every '_' -> ' ', no trimming ("Maat_" -> "Maat ")
      r.name = k;
      ss >> r.points;
      ints(r.c.data(), 6);
      ss >> r.factor;
      ints(r.d.data(), 2);
      t.ranks.push_back(r);
    }
  }
  return t;
}

int rankOf(const PrizeTable& t, long points) {
  for (int i = int(t.ranks.size()) - 1; i >= 0; --i)
    if (t.ranks[size_t(i)].points <= points) return i;
  return 0;
}

long prize(const PrizeTable& t, int event, int index) {
  // out-of-range indices read neighbouring globals in the original (e.g. AnimalKill with TrupIndex 80..85 of the
  // invulnerable swarms, unreachable); event 0x1F reproduces the neighbours 20..22 (FishInNet 0x642d84,
  // MissionMaterial 0x642d88, BeaconPrize 0x642d8c), beyond that (0x642d90, the player pointer 0x642d94) 0
  const bool rk = index >= 0 && index < int(t.ranks.size());
  const PrizeTable::RankRow r = rk ? t.ranks[size_t(index)] : PrizeTable::RankRow{};
  const bool lv = index >= 0 && index < 5;
  switch (event) {
    case 0: return r.c[0];
    case 1: return r.c[1];
    case 2: return r.c[3];
    case 3: return r.c[4];
    case 4: return t.beacon;
    case 5: return t.maat[0];
    case 6: return t.maat[1];
    case 7: return -t.maat[0];
    case 8: return -r.c[2];
    case 9: return -r.c[0];
    case 10: return -r.c[1];
    case 0xB: return lv ? t.level[size_t(index)][0] : 0;
    case 0xC: return lv ? t.level[size_t(index)][1] : 0;
    case 0xD: return lv ? t.level[size_t(index)][2] : 0;
    case 0xE: return lv ? -t.level[size_t(index)][3] : 0;
    case 0xF: return t.remote[0];
    case 0x10: return t.remote[1];
    case 0x11: return t.remote[2];
    case 0x12: return t.remote[3];
    case 0x13: return -t.remote[4];
    case 0x14: return -t.remote[5];
    case 0x15: return -t.transport[0];
    case 0x16: return t.transport[1];
    case 0x17: return t.transport[2];
    case 0x18: return t.remote[6];
    case 0x19: return t.remote[7];
    case 0x1A: return t.missionMaterial;
    case 0x1B: return r.d[0];
    case 0x1C: return r.d[1];
    case 0x1D: return -r.d[0];
    case 0x1E: return -r.d[1];
    case 0x1F:  // DAT_00642d34[index]
      if (index >= 0 && index < 6) return t.animalKill[size_t(index)];
      return index == 20 ? t.fishInNet : index == 21 ? t.missionMaterial : index == 22 ? t.beacon : 0;
    case 0x20: return long(t.fishInNet) * index;
    default: return 0;
  }
}

PointsSink& pointsSink() {
  static PointsSink sink;
  return sink;
}

void awardPoints(long& points, const PrizeTable& t, int event, int index, bool expel) {
  if (pointsSink()) {
    if (event >= 0 && event <= 0x1E) pointsSink()(event, index, expel);
    return;
  }
  points = std::max(0L, points + prize(t, event, index));
}

}  // namespace sarac
