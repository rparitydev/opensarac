#include "server/ram_check.h"

#include <algorithm>

#include "game/animal_chase.h"
#include "server/visibility.h"

namespace sarac::server {

namespace {
// **assumption** A220: the reports are up to 250 ms old (kMinReportMs) and the client's speed changes in that
// time; the server allows a quarter of both speeds plus 200 more impact and half a second of movement for the contact

int speedOf(const net::SubState& s) {
  const int v[3] = {s.vel[0], s.vel[1], s.vel[2]};
  return netSpeed(v);
}
}  // namespace

RamBody bodyOf(const net::SubState& s, const ShipInfo& si, const int32_t ref[3]) {
  RamBody b;
  b.pos[0] = wrapDelta(ref[0], s.pos[0]);
  b.pos[1] = s.pos[1] - ref[1];
  b.pos[2] = wrapDelta(ref[2], s.pos[2]);
  subAxesRad(net::unpackAngle(s.yaw), net::unpackAngle(s.pitch), net::unpackAngle(s.roll), b.side, b.up, b.fwd);
  b.box = si.box;
  b.radius = si.radius;
  b.dockOut = (s.flags & net::SubState::DockDevice) != 0;
  b.dockZ = si.dockingCoord[2];
  return b;
}

net::SubState advanced(const net::SubState& s, int64_t atNet, int capMs) {
  net::SubState o = s;
  const int64_t dt = std::clamp<int64_t>(atNet - s.netTime, 0, capMs);
  for (int k = 0; k < 3; ++k) {
    const int64_t p = int64_t(s.pos[k]) + int64_t(s.vel[k]) * dt / 1000;
    const int64_t w = p % net::kWorldSize;
    o.pos[k] = k == 1 ? int32_t(p) : int32_t(w < 0 ? w + net::kWorldSize : w);
  }
  return o;
}

namespace {
RamTrace traceOf(const net::SubState& s) {
  RamTrace t;
  for (int k = 0; k < 3; ++k) {
    t.pos[size_t(k)] = s.pos[k];
    t.vel[size_t(k)] = s.vel[k];
  }
  t.t = s.netTime;
  return t;
}
// the place of a trace as reported (dt 0) or moved on to atNet (at most capMs)
std::array<int64_t, 3> placeOf(const RamTrace& r, int64_t atNet, int capMs) {
  const int64_t dt = std::clamp<int64_t>(atNet - r.t, 0, capMs);
  return {r.pos[0] + int64_t(r.vel[0]) * dt / 1000, r.pos[1] + int64_t(r.vel[1]) * dt / 1000,
          r.pos[2] + int64_t(r.vel[2]) * dt / 1000};
}
std::vector<RamTrace> inWindow(const net::SubState& last, const std::vector<RamTrace>* h, int64_t atNet, int windowMs) {
  std::vector<RamTrace> out{traceOf(last)};
  if (h)
    for (const RamTrace& r : *h)
      if (r.t >= atNet - windowMs && r.t != last.netTime) out.push_back(r);
  return out;
}
int64_t wrapped(int64_t d) {
  d %= net::kWorldSize;
  if (d > net::kWorldSize / 2) d -= net::kWorldSize;
  if (d < -net::kWorldSize / 2) d += net::kWorldSize;
  return d;
}
}  // namespace

RamVerdict ramVerdict(const net::SubState& rammer, const ShipInfo& ri, const net::SubState& victim, const ShipInfo& vi,
                      int64_t atNet, const RamTolerance& tol, const std::vector<RamTrace>* ha,
                      const std::vector<RamTrace>* hb) {
  RamVerdict v;
  const RamBody a = bodyOf(rammer, ri, rammer.pos), b = bodyOf(victim, vi, rammer.pos);
  const std::vector<RamTrace> ta = inWindow(rammer, ha, atNet, tol.speedWindowMs);
  const std::vector<RamTrace> tb = inWindow(victim, hb, atNet, tol.speedWindowMs);
  auto top = [](const std::vector<RamTrace>& t) {
    int s = 0;
    for (const RamTrace& r : t) {
      const int vv[3] = {r.vel[0], r.vel[1], r.vel[2]};
      s = std::max(s, netSpeed(vv));
    }
    return s;
  };
  const int sa = top(ta), sb = top(tb);
  v.dist = INT64_MAX;
  for (const RamTrace& x : ta)
    for (const RamTrace& y : tb)
      for (int cap : {0, tol.extrapolateMs}) {
        const auto px = placeOf(x, atNet, cap), py = placeOf(y, atNet, cap);
        v.dist = std::min<int64_t>(v.dist, fx::length3(int(wrapped(py[0] - px[0])), int(py[1] - px[1]),
                                                       int(wrapped(py[2] - px[2]))));
      }
  v.reach = ri.radius + vi.radius + (a.dockOut ? ri.dockingCoord[2] : 0) + (b.dockOut ? vi.dockingCoord[2] : 0);
  v.contact = v.dist <= v.reach + int64_t(sa + sb) * tol.contactSpeedPercent / 100 + tol.contactSlackCm;
  v.impact = ramImpact(sa, a.fwd, sb, b.fwd);
  v.face = ramFace(b, a.pos, a.fwd);
  v.limit = impactDamage(v.impact + (sa + sb) * tol.impactSpeedPercent / 100 + tol.impactSlackCm, v.face);
  return v;
}

std::pair<int, int> noiseBounds(const ShipInfo& si) {
  return {si.noisePercent * 25 / 100, si.noisePercent * 150 / 100};
}

bool dockPlausible(const net::SubState& a, const ShipInfo& ai, const net::SubState& b, const ShipInfo& bi,
                   const net::DockRequest& r, int contactSlackCm, int posSlackCm) {
  constexpr uint32_t dev = net::SubState::DockDevice, cap = net::SubState::Capsule;
  if (!(a.flags & dev) || !(b.flags & dev) || (a.flags & cap) || (b.flags & cap)) return false;
  const RamBody ab = bodyOf(a, ai, a.pos), bb = bodyOf(b, bi, a.pos);
  const int64_t dist = fx::length3(bb.pos[0], bb.pos[1], bb.pos[2]);
  if (dist > int64_t(ai.radius + bi.radius + ai.dockingCoord[2] + bi.dockingCoord[2] + contactSlackCm)) return false;
  const DockPose want = dockPose(ab.pos, ab.side, ab.up, ab.fwd, ai.dockingCoord, bi.dockingCoord);
  const int got[3] = {wrapDelta(a.pos[0], r.pos[0]), r.pos[1] - a.pos[1], wrapDelta(a.pos[2], r.pos[2])};
  if (fx::length3(got[0] - want.pos[0], got[1] - want.pos[1], got[2] - want.pos[2]) > posSlackCm) return false;
  // the asked one turns round: its forward row against the asking one's (cos > 0.9) and the same up (cos > 0.9)
  const int64_t df = int64_t(r.fwd[0]) * want.fwd[0] + int64_t(r.fwd[1]) * want.fwd[1] + int64_t(r.fwd[2]) * want.fwd[2];
  const int64_t du = int64_t(r.up[0]) * want.up[0] + int64_t(r.up[1]) * want.up[1] + int64_t(r.up[2]) * want.up[2];
  return df > 943718 && du > 943718;  // 0.9 * 1024 * 1024
}

bool towerReady(const net::SubState& a) {
  return speedOf(a) == 0 && !(a.flags & (net::SubState::Throttle | net::SubState::Capsule)) && a.kingpin.has_value();
}

bool towable(const net::SubState& b) {
  return speedOf(b) == 0 &&
         !(b.flags & (net::SubState::Throttle | net::SubState::Capsule | net::SubState::DockDevice));
}

namespace {
// **assumption** A223: the reports are up to 250 ms old and the kingpin sits on the target's top - 1000 cm more
constexpr int kTowSlackCm = 1000;
int64_t gap(const net::SubState& a, const net::SubState& b) {
  return fx::length3(wrapDelta(a.pos[0], b.pos[0]), b.pos[1] - a.pos[1], wrapDelta(a.pos[2], b.pos[2]));
}
}  // namespace

bool towReach(const net::SubState& a, const net::SubState& b, const ShipInfo& bi) {
  return gap(a, b) <= 3000 + bi.radius + kTowSlackCm;
}

bool towHolds(const net::SubState& a, const net::SubState& b, const ShipInfo& bi) {
  return gap(a, b) <= 3000 + bi.radius + kTowSlackCm + std::max(speedOf(a), speedOf(b));
}

void chaseTarget(const net::SubState& st, const int32_t ref[3], int64_t t, int out[3]) {
  const int64_t dt = std::clamp<int64_t>(t - st.netTime, 0, kChaseExtrapolateMs);
  out[0] = wrapDelta(ref[0], st.pos[0]) + int(st.vel[0] * dt / 1000);
  out[1] = st.pos[1] + int(st.vel[1] * dt / 1000);
  out[2] = wrapDelta(ref[2], st.pos[2]) + int(st.vel[2] * dt / 1000);
}

bool chaseInAnimal(const net::SubState& st, const ShipInfo& si, const int32_t ref[3], int64_t t, const int apos[3],
                   const int adir[3], const ObModel& ob, int margin, int* face) {
  const int32_t r[3] = {ref[0], 0, ref[2]};
  RamBody b = bodyOf(st, si, r);
  chaseTarget(st, ref, t, b.pos);
  int pt[10][3];
  chase::subPoints(b.pos, b.side, b.up, b.fwd, b.box.data(), pt);
  for (const auto& p : pt)
    if (chase::inAnimalBox(p, apos, adir, ob, -margin)) {
      if (face) *face = chase::hitFace(b.pos, b.fwd, apos, adir, ob);
      return true;
    }
  return false;
}

}  // namespace sarac::server
