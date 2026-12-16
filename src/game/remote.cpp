#include "game/remote.h"

#include <algorithm>
#include <cmath>

namespace sarac {

// FUN_00526660 (asm 0x5266c3..0x5267fc): whole 20 ms steps since the report was received, each adding the velocity
// times 20 / 1000 truncated per axis (integer, 0x10624dd3 divide); a towed proxy has velocity 0 (FUN_004a2580)
Vec3 RemoteSubs::predict(const RemoteReport& r, int64_t receivedNet, int64_t t) {
  if (r.towedBy) return r.pos;
  const float steps = float(std::max<int64_t>(t - receivedNet, 0) / kStepMs);
  auto per = [](float v) { return float(int64_t(v) * kStepMs / 1000); };
  return r.pos + Vec3{per(r.vel.x), per(r.vel.y), per(r.vel.z)} * steps;
}

void RemoteSubs::report(const RemoteReport& r, int64_t nowNet) {
  auto [it, isNew] = subs_.try_emplace(r.station);
  Sub& s = it->second;
  if (!isNew && r.netTime <= s.r.netTime) return;
  s.r = r;
  s.receivedNet = nowNet;
  s.cur = r.pos;  // FUN_004a2580: the proxy jumps to the reported place
  s.steps = 0;
  s.lift = 0;
}

// A223: asm 0x4b7050..0x4b706f - the own towed SARAC's ground lift raises the tower's proxy +0x78 as well;
// it stays with the proxy's place until the next report
void RemoteSubs::lift(uint16_t station, float dy) {
  auto it = subs_.find(station);
  if (it == subs_.end()) return;
  it->second.cur.y += dy;
  it->second.lift += dy;
}

void RemoteSubs::update(int64_t nowNet, int64_t dropMs, const Corrector& correct) {
  views_.clear();
  for (auto it = subs_.begin(); it != subs_.end();) {
    Sub& s = it->second;
    if (nowNet - s.receivedNet > dropMs) {
      it = subs_.erase(it);
      continue;
    }
    View v;
    v.station = s.r.station;
    if (correct && !s.r.towedBy) {
      // FUN_00526660: each whole step moves the proxy from where the previous one left it, then FUN_00527050 / the
      // ceiling correct it (asm 0x5266c3..0x5267fc) - a lift over a ridge stays until a report or a sinking velocity
      const int64_t target = std::max<int64_t>(nowNet - s.receivedNet, 0) / kStepMs;
      auto per = [](float vv) { return float(int64_t(vv) * kStepMs / 1000); };
      const Vec3 step{per(s.r.vel.x), per(s.r.vel.y), per(s.r.vel.z)};
      for (; s.steps < target; ++s.steps) s.cur = correct(s.r, s.cur + step);
      v.pos = s.cur;
      v.stepped = true;
    } else {
      v.pos = predict(s.r, s.receivedNet, nowNet);
      v.pos.y += s.lift;
    }
    v.yaw = s.r.yaw;
    v.pitch = s.r.pitch;
    v.roll = s.r.roll;
    v.shipClass = s.r.shipClass;
    v.noise = s.r.noise;
    v.quiet = s.r.quiet;
    v.dockDevice = s.r.dockDevice;
    v.capsule = s.r.capsule;
    v.vel = s.r.towedBy ? Vec3{} : s.r.vel;  // FUN_004a2580: towed -> +0x160..+0x168 = 0
    v.towedBy = s.r.towedBy;
    v.throttle = s.r.throttle;
    v.jammer = s.r.jammer;
    v.sight = s.r.sight;
    v.copy = s.r.copy;
    v.shield = s.r.shield;
    v.blind = s.r.blind;
    v.chaff = s.r.chaff;
    v.damper = s.r.damper;
    v.engine = s.r.engine;
    v.turning = s.r.turning;
    v.guns = s.r.guns;
    v.remain = s.r.remain;
    v.fresh = nowNet - s.r.netTime < kFreshMs;
    views_.push_back(v);
    ++it;
  }
}

std::vector<RemoteVoice> remoteSubVoices(const std::vector<RemoteSubs::View>& views) {
  std::vector<RemoteVoice> out;
  for (const RemoteSubs::View& v : views) {
    for (int code : subVoiceCodes(v.engine, v.turning)) out.push_back({v.station, code, v.pos, v.vel});
  }
  return out;
}

}  // namespace sarac
