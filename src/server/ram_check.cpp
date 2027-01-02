#include "server/ram_check.h"

#include <algorithm>

#include "game/animal_chase.h"
#include "server/visibility.h"

namespace sarac::server {

namespace {
// **assumption** A220: the reports are up to 250 ms old (kMinReportMs) and the client's speed changes in that
// time; the server allows a quarter of both speeds plus 200 more impact and half a second of movement for the contact

int speedOf(const net::SubState& state) {
  const int vel[3] = {state.vel[0], state.vel[1], state.vel[2]};
  return netSpeed(vel);
}
}  // namespace

RamBody bodyOf(const net::SubState& state, const ShipInfo& si, const int32_t ref[3]) {
  RamBody body;
  body.pos[0] = wrapDelta(ref[0], state.pos[0]);
  body.pos[1] = state.pos[1] - ref[1];
  body.pos[2] = wrapDelta(ref[2], state.pos[2]);
  subAxesRad(net::unpackAngle(state.yaw), net::unpackAngle(state.pitch), net::unpackAngle(state.roll), body.side,
             body.up, body.fwd);
  body.box = si.box;
  body.radius = si.radius;
  body.dockOut = (state.flags & net::SubState::DockDevice) != 0;
  body.dockZ = si.dockingCoord[2];
  return body;
}

net::SubState advanced(const net::SubState& state, int64_t atNet, int capMs) {
  net::SubState moved = state;
  const int64_t dt = std::clamp<int64_t>(atNet - state.netTime, 0, capMs);
  for (int k = 0; k < 3; ++k) {
    const int64_t coord = int64_t(state.pos[k]) + int64_t(state.vel[k]) * dt / 1000;
    const int64_t wrappedCoord = coord % net::kWorldSize;
    moved.pos[k] = k == 1 ? int32_t(coord) : int32_t(wrappedCoord < 0 ? wrappedCoord + net::kWorldSize : wrappedCoord);
  }
  return moved;
}

namespace {
RamTrace traceOf(const net::SubState& state) {
  RamTrace trace;
  for (int k = 0; k < 3; ++k) {
    trace.pos[size_t(k)] = state.pos[k];
    trace.vel[size_t(k)] = state.vel[k];
  }
  trace.t = state.netTime;
  return trace;
}
// the place of a trace as reported (dt 0) or moved on to atNet (at most capMs)
std::array<int64_t, 3> placeOf(const RamTrace& trace, int64_t atNet, int capMs) {
  const int64_t dt = std::clamp<int64_t>(atNet - trace.t, 0, capMs);
  return {trace.pos[0] + int64_t(trace.vel[0]) * dt / 1000, trace.pos[1] + int64_t(trace.vel[1]) * dt / 1000,
          trace.pos[2] + int64_t(trace.vel[2]) * dt / 1000};
}
std::vector<RamTrace> inWindow(const net::SubState& last, const std::vector<RamTrace>* history, int64_t atNet,
                               int windowMs) {
  std::vector<RamTrace> out{traceOf(last)};
  if (history)
    for (const RamTrace& trace : *history)
      if (trace.t >= atNet - windowMs && trace.t != last.netTime) out.push_back(trace);
  return out;
}
int64_t wrapped(int64_t delta) {
  delta %= net::kWorldSize;
  if (delta > net::kWorldSize / 2) delta -= net::kWorldSize;
  if (delta < -net::kWorldSize / 2) delta += net::kWorldSize;
  return delta;
}
}  // namespace

RamVerdict ramVerdict(const net::SubState& rammer, const ShipInfo& ri, const net::SubState& victim, const ShipInfo& vi,
                      int64_t atNet, const RamTolerance& tol, const std::vector<RamTrace>* ha,
                      const std::vector<RamTrace>* hb) {
  RamVerdict verdict;
  const RamBody rammerBody = bodyOf(rammer, ri, rammer.pos), victimBody = bodyOf(victim, vi, rammer.pos);
  const std::vector<RamTrace> ta = inWindow(rammer, ha, atNet, tol.speedWindowMs);
  const std::vector<RamTrace> tb = inWindow(victim, hb, atNet, tol.speedWindowMs);
  auto top = [](const std::vector<RamTrace>& traces) {
    int fastest = 0;
    for (const RamTrace& trace : traces) {
      const int vv[3] = {trace.vel[0], trace.vel[1], trace.vel[2]};
      fastest = std::max(fastest, netSpeed(vv));
    }
    return fastest;
  };
  const int sa = top(ta), sb = top(tb);
  verdict.dist = INT64_MAX;
  for (const RamTrace& x : ta)
    for (const RamTrace& y : tb)
      for (int cap : {0, tol.extrapolateMs}) {
        const auto px = placeOf(x, atNet, cap), py = placeOf(y, atNet, cap);
        verdict.dist = std::min<int64_t>(
            verdict.dist, fx::length3(int(wrapped(py[0] - px[0])), int(py[1] - px[1]), int(wrapped(py[2] - px[2]))));
      }
  verdict.reach = ri.radius + vi.radius + (rammerBody.dockOut ? ri.dockingCoord[2] : 0) +
                  (victimBody.dockOut ? vi.dockingCoord[2] : 0);
  verdict.contact =
      verdict.dist <= verdict.reach + int64_t(sa + sb) * tol.contactSpeedPercent / 100 + tol.contactSlackCm;
  verdict.impact = ramImpact(sa, rammerBody.fwd, sb, victimBody.fwd);
  verdict.face = ramFace(victimBody, rammerBody.pos, rammerBody.fwd);
  verdict.limit =
      impactDamage(verdict.impact + (sa + sb) * tol.impactSpeedPercent / 100 + tol.impactSlackCm, verdict.face);
  return verdict;
}

std::pair<int, int> noiseBounds(const ShipInfo& si) {
  return {si.noisePercent * 25 / 100, si.noisePercent * 150 / 100};
}

bool dockPlausible(const net::SubState& subA, const ShipInfo& ai, const net::SubState& subB, const ShipInfo& bi,
                   const net::DockRequest& request, int contactSlackCm, int posSlackCm) {
  constexpr uint32_t dev = net::SubState::DockDevice, cap = net::SubState::Capsule;
  if (!(subA.flags & dev) || !(subB.flags & dev) || (subA.flags & cap) || (subB.flags & cap)) return false;
  const RamBody ab = bodyOf(subA, ai, subA.pos), bb = bodyOf(subB, bi, subA.pos);
  const int64_t dist = fx::length3(bb.pos[0], bb.pos[1], bb.pos[2]);
  if (dist > int64_t(ai.radius + bi.radius + ai.dockingCoord[2] + bi.dockingCoord[2] + contactSlackCm)) return false;
  const DockPose want = dockPose(ab.pos, ab.side, ab.up, ab.fwd, ai.dockingCoord, bi.dockingCoord);
  const int got[3] = {wrapDelta(subA.pos[0], request.pos[0]), request.pos[1] - subA.pos[1],
                      wrapDelta(subA.pos[2], request.pos[2])};
  if (fx::length3(got[0] - want.pos[0], got[1] - want.pos[1], got[2] - want.pos[2]) > posSlackCm) return false;
  // the asked one turns round: its forward row against the asking one's (cos > 0.9) and the same up (cos > 0.9)
  const int64_t df = int64_t(request.fwd[0]) * want.fwd[0] + int64_t(request.fwd[1]) * want.fwd[1] +
                     int64_t(request.fwd[2]) * want.fwd[2];
  const int64_t du =
      int64_t(request.up[0]) * want.up[0] + int64_t(request.up[1]) * want.up[1] + int64_t(request.up[2]) * want.up[2];
  return df > 943718 && du > 943718;  // 0.9 * 1024 * 1024
}

bool towerReady(const net::SubState& state) {
  return speedOf(state) == 0 && !(state.flags & (net::SubState::Throttle | net::SubState::Capsule)) &&
         state.kingpin.has_value();
}

bool towable(const net::SubState& state) {
  return speedOf(state) == 0 &&
         !(state.flags & (net::SubState::Throttle | net::SubState::Capsule | net::SubState::DockDevice));
}

namespace {
// **assumption** A223: the reports are up to 250 ms old and the kingpin sits on the target's top - 1000 cm more
constexpr int kTowSlackCm = 1000;
int64_t gap(const net::SubState& subA, const net::SubState& subB) {
  return fx::length3(wrapDelta(subA.pos[0], subB.pos[0]), subB.pos[1] - subA.pos[1],
                     wrapDelta(subA.pos[2], subB.pos[2]));
}
}  // namespace

bool towReach(const net::SubState& tower, const net::SubState& towed, const ShipInfo& bi) {
  return gap(tower, towed) <= 3000 + bi.radius + kTowSlackCm;
}

bool towHolds(const net::SubState& tower, const net::SubState& towed, const ShipInfo& bi) {
  return gap(tower, towed) <= 3000 + bi.radius + kTowSlackCm + std::max(speedOf(tower), speedOf(towed));
}

void chaseTarget(const net::SubState& st, const int32_t ref[3], int64_t atNet, int out[3]) {
  const int64_t dt = std::clamp<int64_t>(atNet - st.netTime, 0, kChaseExtrapolateMs);
  out[0] = wrapDelta(ref[0], st.pos[0]) + int(st.vel[0] * dt / 1000);
  out[1] = st.pos[1] + int(st.vel[1] * dt / 1000);
  out[2] = wrapDelta(ref[2], st.pos[2]) + int(st.vel[2] * dt / 1000);
}

bool chaseInAnimal(const net::SubState& st, const ShipInfo& si, const int32_t ref[3], int64_t atNet, const int apos[3],
                   const int adir[3], const ObModel& ob, int margin, int* face) {
  const int32_t origin[3] = {ref[0], 0, ref[2]};
  RamBody body = bodyOf(st, si, origin);
  chaseTarget(st, ref, atNet, body.pos);
  int pt[10][3];
  chase::subPoints(body.pos, body.side, body.up, body.fwd, body.box.data(), pt);
  for (const auto& point : pt)
    if (chase::inAnimalBox(point, apos, adir, ob, -margin)) {
      if (face) *face = chase::hitFace(body.pos, body.fwd, apos, adir, ob);
      return true;
    }
  return false;
}

}  // namespace sarac::server
