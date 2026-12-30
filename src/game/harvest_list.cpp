// The Ernte list of the cockpit (game/harvest_list.h).
#include "game/harvest_list.h"

#include <algorithm>

namespace sarac {

// FUN_00441d00: per group a blank entry and a header entry (both 0x8000), then every KLP item of that type code;
// +0x1C0[g] = index of the blank entry.
void HarvestList::build(const Catalog& catalog) {
  list.clear();
  for (int g = 0; g < 5; ++g) {
    start[g] = int(list.size());
    list.push_back(-1);
    list.push_back(-1);
    for (size_t i = 0; i < catalog.items.size(); ++i)
      if (goodsTypeCode(catalog.items[i]) == kCodes[g]) list.push_back(int(i));
  }
}

std::vector<int> HarvestList::window(int rows) {
  visible = std::max(1, rows);  // +0x1E4 (computed from the display height in FUN_00441e70)
  std::vector<int> out;
  const int n = int(list.size());
  if (n == 0) return out;
  for (int i = 0; i < visible; ++i) out.push_back((top + i) % n);  // circular list
  if (cursor > visible - 1) cursor = visible - 1;
  return out;
}

// FUN_00442600 (-1) / FUN_00442660 (+1)
void HarvestList::step(int dir) {
  const int n = int(list.size());
  if (n == 0) return;
  if (dir < 0) {
    if (--cursor < 0) {
      cursor = 0;
      if (--top < 0) top = n - 1;
    }
  } else if (++cursor > visible - 1) {
    cursor = visible - 1;
    if (++top > n - 1) top -= n;
  }
}

// FUN_00460600 (-1) / FUN_00460620 (+1): jump to the previous/next group, cursor on its header row
void HarvestList::groupStep(int dir) {
  if (dir < 0) group = group == 0 ? 4 : group - 1;
  else group = group < 4 ? group + 1 : 0;
  cursor = 1;
  top = start[group];
}

// FUN_00460580 / FUN_004605c0: first press steps at once, then every 201 ms while held (accumulator
// DAT_0063518c / DAT_00635190 >= 0xC9)
bool HarvestList::press(int dir, bool down) {
  if (down) {
    held = dir;
    holdMs = 0;
    return true;
  }
  if (held == dir) held = 0;
  return false;
}

bool HarvestList::hold(float ms) {
  if (held == 0) return false;
  holdMs += ms;
  if (holdMs < 201) return false;
  holdMs = 0;
  return true;
}

int HarvestList::selectedId(const Catalog& catalog) const {  // FUN_004429f0: id (+0x34) of the selected KLP goods, 0 on blank/header
  const int n = int(list.size());
  if (n == 0) return 0;
  const int e = list[size_t((top + cursor) % n)];
  if (e < 0) return 0;
  const CatalogItem& it = catalog.items[size_t(e)];
  return organic(it) ? it.id : 0;
}

int HarvestList::selectedCode(const Catalog& catalog) const {  // FUN_00442a50: type code of the selected row (header -> next item)
  const int n = int(list.size());
  if (n == 0) return 0xc;
  int k = (top + cursor) % n;
  if (list[size_t(k)] < 0) {
    if (list[size_t((k + 1) % n)] < 0) return 0xc;
    k = (k + 1) % n;
  }
  return goodsTypeCode(catalog.items[size_t(list[size_t(k)])]);
}

}  // namespace sarac
