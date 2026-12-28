#include "game/outpost_links.h"

#include <algorithm>

namespace sarac {

bool OutpostLinks::warnOnce(int oi, const std::string& msg) {
  const bool show = warned != oi || warnText != msg;  // once per approach
  warned = oi;
  warnText = msg;
  return show;
}

void recordOutpostBoxes(std::vector<Player::OutpostState>& v, int oi, const Outpost& o) {
  Player::OutpostState st{oi, {}};
  for (const OutpostPart& p : o.platforms) st.boxes.push_back(p.box);
  auto it = std::find_if(v.begin(), v.end(), [&](const Player::OutpostState& x) { return x.index == oi; });
  if (it != v.end()) *it = st; else v.push_back(st);
}

}  // namespace sarac
