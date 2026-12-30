#include "game/refinery_links.h"

namespace sarac {

bool RefineryLift::set(bool up, bool animate, double nowMs) {
  if (raised == up) return false;
  raised = up;
  if (!animate) return true;
  if (!anim) { anim = true; start = nowMs; }
  else if (start < nowMs) start = start - 10000.0 + nowMs;  // as in the original (unsigned arithmetic)
  else start = nowMs;
  return false;
}

float RefineryLift::y(double nowMs, bool animate) {
  const int lo = top + 1000, hi = top + 2000;
  if (animate && anim) {
    const double u = nowMs - start;
    if (u <= 10000.0) {
      const int a = raised ? lo : hi, b = raised ? hi : lo;
      return float(int((b - a) * u / 10000.0) + a);
    }
    anim = false;
  }
  return float(raised ? hi : lo);
}

void RefinerySellWatch::note(const std::vector<Refinery>& refs, int ri, long long nowS) {
  if (ri < 0 || ri >= int(refs.size())) return;
  if (checks.size() < refs.size()) checks.resize(refs.size());
  const Refinery& r = refs[size_t(ri)];
  RefLevelCheck& c = checks[size_t(ri)];
  c.on = r.activeLevel(nowS) != r.level();
  if (c.on) c.s = nowS;
}

std::vector<int> RefinerySellWatch::tick(const std::vector<Refinery>& refs, int homeSel, long long nowS, double clockMs) {
  if (open >= 0 && clockMs >= endMs) open = -1;  // expired: callback(4) does nothing
  if (checks.size() < refs.size()) checks.resize(refs.size());
  const bool second = nowS != lastS;
  lastS = nowS;
  std::vector<int> asks;
  for (int ri = 0; ri < int(refs.size()); ++ri) {
    const Refinery& r = refs[size_t(ri)];
    RefLevelCheck& c = checks[size_t(ri)];
    // 0x518f57: +0x164 set and FUN_0045adf0 != +0x168 (once per second)
    if (second && c.on && nowS != c.s) {
      const int cur = r.activeLevel(nowS), old = r.activeLevel(c.s);  // FUN_00516ce0(1) / FUN_00516de0(+0x168)
      // old < 4, built > 3, FUN_00517bb0, not in the refinery screen (DAT_005dbd40 & 2; the world stands there);
      // FUN_004aeb50 (server notice) has no offline effect
      if (cur != old && old < 4 && r.level() > 3 && canSellToCity(r, homeSel, nowS)) c.ask = true;
      if (cur == r.level()) c.on = false; else c.s = nowS;
    }
    // 0x51903f: +0x16C and the economy table (FUN_004aeb00: offline always present)
    if (c.ask) {
      c.ask = false;
      if (canSellToCity(r, homeSel, nowS)) asks.push_back(ri);
    }
  }
  return asks;
}

void RefinerySellWatch::ask(int ri, const std::string& question, double clockMs) {
  text = question;
  open = ri;
  endMs = clockMs + 10000;
}

int RefinerySellWatch::answer() {
  const int ri = open;
  open = -1;
  return ri;
}

}  // namespace sarac
