#include "game/moves.h"

#include <cstdlib>

#include "core/fixmath.h"

namespace sarac {
namespace {

using P3 = std::array<int, 3>;

// the seven movement types FUN_0049f420..FUN_0049fa10 (ECX/stack: group, pivot point, value, relative +0x34).
// Absolute: vertices and the flagged points of the group from their base positions; relative: only the vertices,
// from their current positions.
void transform(const ObModel& m, MoveState& s, int gi, int pi, int type, int v, bool rel) {
  if (gi < 0) return;
  const ObMoveGroup& g = m.moveGroups[size_t(gi)];
  const P3 piv = pi >= 0 ? s.points[size_t(pi)] : P3{};
  // f(dst, src, vertexAbs): only the moved coordinates are written; absolute rotations of vertices also copy the
  // axis coordinate from the base (FUN_0049f420: x = base x), translations write just their axis
  auto each = [&](auto&& f) {
    if (rel) {
      for (int k : g.verts) { const P3 c = s.verts[size_t(k)]; f(s.verts[size_t(k)], c, false); }
      return;
    }
    for (int k : g.points)
      if (m.movePoints[size_t(k)].flag != 0) f(s.points[size_t(k)], s.basePoints[size_t(k)], false);
    for (int k : g.verts) f(s.verts[size_t(k)], s.baseVerts[size_t(k)], true);
  };
  switch (type) {
    case 1: case 2: case 3: {  // rotation about x / y / z through the pivot (FUN_0047b0e0 sin, FUN_0047b060 cos)
      const int sn = fx::sin1024(v), cs = fx::cos1024(v), oc = 0x400 - cs;
      if (type == 1) {
        const int a = piv[2] * oc - piv[1] * sn, b = piv[1] * oc + piv[2] * sn;
        each([&](P3& d, const P3& q, bool full) {
          const int y = (q[1] * cs - q[2] * sn + b) >> 10, z = (q[1] * sn + a + q[2] * cs) >> 10;
          if (full) d[0] = q[0];
          d[1] = y; d[2] = z;
        });
      } else if (type == 2) {
        const int a = piv[2] * oc + piv[0] * sn, b = piv[0] * oc - piv[2] * sn;
        each([&](P3& d, const P3& q, bool full) {
          const int x = (q[0] * cs + b + q[2] * sn) >> 10, z = (q[2] * cs - q[0] * sn + a) >> 10;
          if (full) d[1] = q[1];
          d[0] = x; d[2] = z;
        });
      } else {
        const int a = piv[1] * oc - piv[0] * sn, b = piv[0] * oc + piv[1] * sn;
        each([&](P3& d, const P3& q, bool full) {
          const int x = (q[0] * cs - q[1] * sn + b) >> 10, y = (q[0] * sn + a + q[1] * cs) >> 10;
          if (full) d[2] = q[2];
          d[0] = x; d[1] = y;
        });
      }
      break;
    }
    case 4: case 5: case 6: {  // translation along x / y / z (only that coordinate)
      const size_t ax = size_t(type - 4);
      each([&](P3& d, const P3& q, bool) { d[ax] = q[ax] + v; });
      break;
    }
    case 7:  // radial: p + p * v / |p| (FUN_00575e72; points at the origin stay)
      each([&](P3& d, const P3& q, bool) {
        const int r = fx::length3(q[0], q[1], q[2]);
        if (r <= 0) return;
        const P3 c = q;
        for (size_t i = 0; i < 3; ++i) d[i] = c[i] + c[i] * v / r;
      });
      break;
    default: break;  // "Unknown movement type %i"
  }
}

// FUN_004a0140: 0 = MovedThing at its target and not dirty, 2 = rotation, else 1
int activeKind(const ObMove& d, const MoveState::Move& x) {
  if (!d.permanent && x.cur == x.target && !x.dirty) return 0;
  const int t = d.flags & 0x3FF;
  return (t == 0 || t > 3) ? 1 : 2;
}

}  // namespace

void MoveState::init(const ObModel& m, uint32_t now) {
  verts = baseVerts = m.points;
  points.clear();
  for (const ObMovePoint& p : m.movePoints) points.push_back(p.p);
  basePoints = points;
  moves.assign(m.moves.size(), Move{});
  for (size_t k = 0; k < m.moves.size(); ++k) {
    const ObMove& d = m.moves[k];
    Move& x = moves[k];
    // FUN_0049fca0 / FUN_0049fd40: the first group (list order) with a point of that id
    for (size_t gi = 0; gi < m.moveGroups.size() && x.point < 0; ++gi)
      for (int pk : m.moveGroups[gi].points)
        if (m.movePoints[size_t(pk)].id == d.point) { x.group = int(gi); x.point = pk; break; }
    if (d.permanent) {  // start now, end = now + duration, speed +0x14, value 0
      x.start = now;
      x.end = now + uint32_t(d.duration);
      x.delta = d.speed;
    }
    // MovedThing: +0x24/+0x28 stay uninitialised in the original (operator new) - here 0 **assumption** A155
  }
  ready = true;
}

bool MoveState::set(const ObModel& m, int thing, int target, int speed, int duration, uint32_t now) {
  if (!ready) init(m, now);
  bool found = false;
  for (size_t k = 0; k < m.moves.size(); ++k) {
    if (m.moves[k].permanent || m.moves[k].thing != thing) continue;
    found = true;
    Move& x = moves[k];  // FUN_0049fdd0
    const int cur = x.cur;
    x.delta = speed;
    if ((cur != x.startValue && x.startValue != x.target) || now - x.start > 1000u) x.start = now;
    x.startValue = cur;
    x.target = target;
    x.duration = duration;
    if (duration != 0) {
      x.end = x.start + uint32_t(duration);
      x.delta = target - cur;
      continue;
    }
    if (speed == 0) {
      x.start = x.end = now;
    } else {
      x.end = uint32_t((std::abs(target - cur) << 2) / speed) + x.start;
      if (target < cur) x.delta = -speed;
    }
  }
  return found;
}

void MoveState::apply(const ObModel& m, uint32_t now, uint32_t frameMs) {
  if (!m.animated()) return;
  if (!ready) init(m, now);
  // combinations: one active member makes all members dirty and puts the group back to its base (FUN_0049f3e0)
  for (const ObMoveCombination& c : m.moveCombinations) {
    for (int k : c.moves) {
      if (!moves[size_t(k)].alive || activeKind(m.moves[size_t(k)], moves[size_t(k)]) == 0) continue;
      for (int j : c.moves) moves[size_t(j)].dirty = true;
      if (const int gi = m.moveGroupIndex(c.group); gi >= 0)
        for (int v : m.moveGroups[size_t(gi)].verts) verts[size_t(v)] = baseVerts[size_t(v)];
      break;
    }
  }
  for (size_t k = 0; k < m.moves.size(); ++k) {  // FUN_0049fe90
    const ObMove& d = m.moves[k];
    Move& x = moves[k];
    if (!x.alive || now < x.start) continue;
    const uint32_t end = x.end;
    int v;
    if (!d.permanent) {
      if (x.cur == x.target && !x.dirty) continue;
      if (now >= end) x.cur = x.target;
      else if (x.duration != 0) x.cur = int32_t(uint32_t(now - x.start) * uint32_t(x.delta)) / x.duration + x.startValue;
      else x.cur = (int32_t(uint32_t(now - x.start) * uint32_t(x.delta)) >> 2) + x.startValue;
      v = x.cur;
    } else if (d.flags & 0x400) {  // swinging: sin(((now - start) << 8) / (end - start)) * speed >> 10
      const uint32_t span = end - x.start;
      const uint32_t arg = span ? ((now - x.start) << 8) / span : 0;
      v = int32_t(uint32_t(fx::sin1024(int(arg))) * uint32_t(x.delta)) >> 10;
      if (d.flags & 0x1000) {  // x 1.5, clamped to +-|speed|
        v = v * 3 / 2;
        const int lim = std::abs(x.delta);
        if (v > lim) v = lim;
        else if (v < -lim) v = -lim;
      }
    } else if (x.start == end) {  // endless: + speed per draw (0x800) or + speed * frame time / 16
      x.cur += (d.flags & 0x800) ? x.delta : (int32_t(uint32_t(x.delta) * frameMs) >> 4);
      v = x.cur;
    } else if (now >= end) {
      v = x.delta;
    } else {  // FUN_00575edd: (now - start) * speed / (end - start), 64-bit product
      v = int(int64_t(int32_t(now - x.start)) * x.delta / int32_t(end - x.start));
    }
    transform(m, *this, x.group, x.point, d.flags & 0x3FF, v, d.relative);
    x.dirty = false;
    // a timed PermanentMove that has ended: its result becomes the new base, the move is removed
    if (now <= end || x.start == end || (d.flags & 0x400) || !d.permanent) continue;
    if (x.group >= 0) {
      const ObMoveGroup& g = m.moveGroups[size_t(x.group)];
      for (int pk : g.points) basePoints[size_t(pk)] = points[size_t(pk)];
      for (int vk : g.verts) baseVerts[size_t(vk)] = verts[size_t(vk)];
    }
    x.alive = false;
  }
  deform(m, now);
}

void MoveState::deform(const ObModel& m, uint32_t now) {
  shown = verts;
  if (m.transforms.empty()) return;
  const int t = int(now & 0xFFFF);
  auto muldiv = [](int a, int b, int c) { return int(int64_t(a) * b / c); };       // FUN_00575edd
  auto mulsh = [](int a, int b) { return int32_t(uint64_t(int64_t(a) * b) >> 10); };  // FUN_00575f42 (shrd 10)
  auto sn = [](int a) { return fx::sin1024(a); };
  for (const ObTransform& tf : m.transforms) {
    const int gi = m.moveGroupIndex(tf.group);
    if (gi < 0) continue;  // "Can't find move group %i for transformation"
    for (int vk : m.moveGroups[size_t(gi)].verts) {
      P3& p = shown[size_t(vk)];
      switch (tf.kind) {
        case 1: case 2: case 3:  // one axis: + A * sin(t * B / 1000) >> 10
          p[size_t(tf.kind - 1)] += mulsh(tf.a, sn(muldiv(t, tf.b, 1000)));
          break;
        case 5: {  // wobble along z
          const int s = sn(t + p[2]);
          p[0] += s >> 6; p[1] += s >> 5; p[2] += s >> 6;
          break;
        }
        case 6: {
          p[0] += sn(p[1] + t) >> 6;
          const int u = p[0] + 2 * t;
          p[1] += sn(u) >> 6;
          p[2] += (sn(p[1] + t) >> 5) + (sn(u) >> 5);
          break;
        }
        case 7: case 11: {  // wave along z: A * sin(z * C / 100 + t * B / 1000) >> 10 on x (11: also on y)
          const int v = mulsh(tf.a, sn(muldiv(p[2], tf.c, 100) + muldiv(t, tf.b, 1000)));
          p[0] += v;
          if (tf.kind == 11) p[1] += v;
          break;
        }
        case 9: {  // pulse: every coordinate * (1024 + sin(t * B / 1000) / A) >> 10
          if (tf.a == 0) break;
          const int f = sn(muldiv(t, tf.b, 1000)) / tf.a + 0x400;
          for (int& c : p) c = mulsh(c, f);
          break;
        }
        case 10: {  // wing beat: y += (sin(t/2) * A - sin(z + t/2) * B) * |x| >> 20
          const int th = int(uint32_t(t) >> 1), ax = std::abs(p[0]);
          const int e1 = int32_t(uint32_t(sn(p[2] + th)) * uint32_t(tf.b) * uint32_t(ax)) >> 20;
          const int e2 = int32_t(uint32_t(sn(th)) * uint32_t(tf.a) * uint32_t(ax)) >> 20;
          p[1] += e2 - e1;
          break;
        }
        case 0x14: {
          const int z = p[2];
          p[0] += sn(t + 4 * z) >> 6;
          p[1] += sn(z + t) >> 5;
          break;
        }
        default: break;
      }
    }
  }
}

}  // namespace sarac
