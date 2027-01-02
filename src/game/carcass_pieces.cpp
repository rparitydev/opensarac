#include "game/carcass_pieces.h"

#include <algorithm>
#include <cmath>
#include "game/tick.h"

namespace sarac {

void spawnCarcassPieces(std::vector<CarcassPiece>& out, const CatalogItem& it, uint32_t seed, const Vec3& at,
                        const Vec3& side, const Vec3& up, const Vec3& dir, const ObModel* box,
                        const std::vector<const SceneModel*>& variants, const std::function<const SceneModel*()>& itemModel) {
  MsvcRand r{seed};
  auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return r.range(a, b); };  // FUN_0047b1f0
  const int count = range(it.place[2], it.place[3]);
  const int nvar = int(variants.size()), n1 = it.place[1];
  for (int k = 0; k < count; ++k) {
    CarcassPiece p;
    p.item = &it;
    const int rx = box ? range(box->minX, box->maxX) : 0;
    const int ry = box ? range(box->minY, box->maxY) : 0;
    const int rz = box ? range(box->minZ, box->maxZ) : 0;
    p.pos = at + side * float(rx) + up * float(ry) + dir * float(rz);
    int var = k < n1 ? k : (n1 + 1 < nvar ? range(n1, nvar - 1) : n1);
    var = std::clamp(var, 0, std::max(0, nvar - 1));
    p.variant = var;
    p.model = nvar > 0 && variants[size_t(var)] ? variants[size_t(var)] : itemModel();
    const int a = range(0, 0x3FF);
    p.hx = int(std::lround(std::sin(a * 2.0 * M_PI / 1024.0) * 1024.0));  // FUN_0047b0e0 -> +0x14
    p.hz = int(std::lround(std::cos(a * 2.0 * M_PI / 1024.0) * 1024.0));  // FUN_0047b060 -> +0x1C
    p.hs = range(500, 1000);
    p.axis = range(0, 5);
    out.push_back(p);
  }
}

// turn by 0x50/1024 about the axis +0x2C (FUN_004b0820..FUN_004b0aa0: 0/1 dir -/+ side, 2/3 dir +/- up, 4/5 up -/+
// side, re-orthonormalised FUN_00553370), speed -5 while > 0, move along the heading by speed * 20 / 1000, vertical
// speed -5 down to -500, y += vs * 20 / 1000; with vs < 1 and the object in the ground (FUN_005414c0) it lands
void carcassPieceFall(CarcassPiece& p, const std::function<float(float, float)>& ground) {
  auto gram = [](Vec3& a, Vec3& b, Vec3& c) {
    auto n = [](Vec3 v) { const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); return l > 0 ? v * (1.0f / l) : v; };
    auto dot = [](const Vec3& u, const Vec3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
    a = n(a);
    b = n(b - a * dot(b, a));
    c = n(c - a * dot(c, a) - b * dot(c, b));
  };
  const float k = 0x50 / 1024.0f;
  switch (p.axis) {
    case 0: p.dir = p.dir - p.side * k; gram(p.dir, p.up, p.side); break;
    case 1: p.dir = p.dir + p.side * k; gram(p.dir, p.up, p.side); break;
    case 2: p.dir = p.dir + p.up * k; gram(p.dir, p.side, p.up); break;
    case 3: p.dir = p.dir - p.up * k; gram(p.dir, p.side, p.up); break;
    case 4: p.up = p.up - p.side * k; gram(p.up, p.dir, p.side); break;
    default: p.up = p.up + p.side * k; gram(p.up, p.dir, p.side); break;
  }
  if (p.hs > 0) p.hs -= 5;
  const int step = perTick(p.hs);
  p.pos.x += float((step * p.hx) >> 10);
  p.pos.z += float((step * p.hz) >> 10);
  if (p.vs > -500) p.vs -= 5;
  p.pos.y += float(perTick(p.vs));
  if (p.vs < 1 && p.model) {
    // FUN_005414c0: the 8 corners of the turned box (+0xB8..+0xCC along the rows), max(terrain (vtable +0x6C) - y)
    const ObModel& b = p.model->ob;
    float low = 1e30f;
    for (int c = 0; c < 8; ++c) {
      const Vec3 q = p.pos + p.side * float(c & 1 ? b.maxX : b.minX) + p.up * float(c & 2 ? b.maxY : b.minY) +
                     p.dir * float(c & 4 ? b.maxZ : b.minZ);
      low = std::min(low, q.y - ground(q.x, q.z));
    }
    if (low < 0) {
      p.pos.y -= low;
      p.landed = true;
      p.timer = meatPiece(p) ? 5000 : 0;
    }
  }
}

bool carcassPieceBleeds(CarcassPiece& p, MsvcRand& r) {
  if (!meatPiece(p) || (p.blood -= 20) >= 1) return false;
  const int t = p.timer / 10;
  p.blood = r.next() % 501 + 1500 - t;
  return true;
}

}  // namespace sarac
