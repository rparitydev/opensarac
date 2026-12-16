#include "game/animal_chase.h"

#include <cmath>
#include <cstdlib>

namespace sarac::chase {

namespace {
void norm3(int v[3]) {  // FUN_00553290(10)
  const int l = fx::length3(v[0], v[1], v[2]);
  if (l != 0)
    for (int k = 0; k < 3; ++k) v[k] = fx::shiftDiv(v[k], 10, l);
}
bool eq3(const int a[3], const int b[3]) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2]; }
// the animal's rows (FUN_00402b60): forward = dir, side = (dir.z, 0, -dir.x) normalised, up = forward x side
void rows(const int adir[3], double side[3], double up[3], double fwd[3]) {
  const double l = std::sqrt(double(adir[0]) * adir[0] + double(adir[1]) * adir[1] + double(adir[2]) * adir[2]);
  for (int k = 0; k < 3; ++k) fwd[k] = l > 0 ? adir[k] / l : (k == 2 ? 1.0 : 0.0);
  const double h = std::sqrt(fwd[2] * fwd[2] + fwd[0] * fwd[0]);
  side[0] = h > 0 ? fwd[2] / h : 1.0;
  side[1] = 0;
  side[2] = h > 0 ? -fwd[0] / h : 0.0;
  up[0] = fwd[1] * side[2] - fwd[2] * side[1];
  up[1] = fwd[2] * side[0] - fwd[0] * side[2];
  up[2] = fwd[0] * side[1] - fwd[1] * side[0];
}
}  // namespace

void step(Animal& an, const int T[3], const Ground& ground) {
  // chase: target = SARAC - FpCoor (1024 long); angle = acos of the clamped dot / 2^20; at most 0.0062831852 rad per
  // tick: d' = cos d + sin p, p = n((d x t) x d) ((d.z, 0, -d.x) when +0x32 == -n(SARAC - +0x26)); speed 400 cm/s
  // unless the angle exceeds acos(0.78539815) (the original passes pi/4 to acos), then 200; 20 * speed / 1000 cm per
  // tick; y >= ground(+0x26) + 100
  double* f = an.fp;
  double angle = 0;
  int iv[3] = {T[0] - an.pos[0], T[1] - an.pos[1], T[2] - an.pos[2]};
  if (iv[0] || iv[1] || iv[2]) {
    double tv[3] = {double(T[0]) - f[0], double(T[1]) - f[1], double(T[2]) - f[2]};
    norm3(iv);
    if (!eq3(an.dir, iv)) {
      const double l = std::sqrt(tv[0] * tv[0] + tv[1] * tv[1] + tv[2] * tv[2]) * 0.0009765625;
      for (double& v : tv) v /= l;
      double c = (tv[0] * f[3] + tv[1] * f[4] + tv[2] * f[5]) * 9.5367431640625e-07;
      if (c > 1.0) c = 1.0;
      else if (c < -1.0) c = -1.0;
      angle = std::acos(c);
      if (angle <= 0.0062831852) { f[3] = tv[0]; f[4] = tv[1]; f[5] = tv[2]; }
      else {
        double p[3];
        const int nI[3] = {-iv[0], -iv[1], -iv[2]};
        if (eq3(an.dir, nI)) { p[0] = f[5]; p[1] = 0; p[2] = -f[3]; }
        else {
          const double c1[3] = {tv[2] * f[4] - tv[1] * f[5], tv[0] * f[5] - tv[2] * f[3], tv[1] * f[3] - tv[0] * f[4]};
          p[0] = c1[1] * f[5] - c1[2] * f[4];
          p[1] = c1[2] * f[3] - c1[0] * f[5];
          p[2] = c1[0] * f[4] - c1[1] * f[3];
          const double pl = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) * 0.0009765625;
          for (double& v : p) v /= pl;
        }
        const double cs = std::cos(0.0062831852), sn = std::sin(0.0062831852);
        for (int k = 0; k < 3; ++k) f[3 + k] = cs * f[3 + k] + sn * p[k];
        const double dl = std::sqrt(f[3] * f[3] + f[4] * f[4] + f[5] * f[5]) * 0.0009765625;
        for (int k = 0; k < 3; ++k) f[3 + k] /= dl;
      }
    }
  }
  const int speed = std::acos(0.78539815) < angle ? 200 : 400;
  const double stepCm = double(uint32_t(speed * 20) / 1000u);
  for (int k = 0; k < 3; ++k) f[k] += stepCm * f[3 + k] * 0.0009765625;
  const int g = int(ground(float(an.pos[0]), float(an.pos[2])));  // terrain vtable +0x6C at +0x26
  if (double(g + 100) > f[1]) f[1] = double(g + 100);
  for (int k = 0; k < 3; ++k) { an.dir[k] = int(f[3 + k]); an.pos[k] = int(f[k]); }  // FUN_00404ae0 (ftol)
}

void subPoints(const int pos[3], const int side[3], const int up[3], const int fwd[3], const int box[6], int out[10][3]) {
  auto at = [&](int sx, int uy, int fz, int o[3]) {
    for (int k = 0; k < 3; ++k)
      o[k] = pos[k] + int(std::lround((double(side[k]) * sx + double(up[k]) * uy + double(fwd[k]) * fz) / 1024.0));
  };
  int n = 0;
  for (int sx : {box[1], box[0]})
    for (int uy : {box[3], box[2]})
      for (int fz : {box[5], box[4]}) at(sx, uy, fz, out[n++]);
  at(0, 0, box[4], out[8]);  // nose
  for (int k = 0; k < 3; ++k) out[9][k] = pos[k];  // centre
}

bool inAnimalBox(const int p[3], const int apos[3], const int adir[3], const ObModel& ob, int margin) {
  const int box[6] = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ};
  double s[3], u[3], f[3];
  rows(adir, s, u, f);
  const double d[3] = {double(p[0]) - apos[0], double(p[1]) - apos[1], double(p[2]) - apos[2]};
  const double lx = s[0] * d[0] + s[1] * d[1] + s[2] * d[2], ly = u[0] * d[0] + u[1] * d[1] + u[2] * d[2];
  const double lz = f[0] * d[0] + f[1] * d[1] + f[2] * d[2];
  const double m = margin;
  return lx >= box[1] - m && lx <= box[0] + m && ly >= box[3] - m && ly <= box[2] + m && lz >= box[5] - m &&
         lz <= box[4] + m && ob.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz)));
}

int hitFace(const int subPos[3], const int subFwd[3], const int apos[3], const int adir[3], const ObModel& ob) {
  const int box[6] = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ}, radius = ob.radius;
  double s[3], u[3], f[3];
  rows(adir, s, u, f);
  const int r2 = 2 * radius;  // q = player - dir * 2 * radius (+0x18) >> 10
  int q[3];
  for (int k = 0; k < 3; ++k) q[k] = subPos[k] - (subFwd[k] * r2 >> 10) - apos[k];
  auto row = [&](const double r[3]) {
    return (int(std::lround(r[0] * 1024)) * q[0] + int(std::lround(r[1] * 1024)) * q[1] +
            int(std::lround(r[2] * 1024)) * q[2]) >> 10;
  };
  const int lx = row(s), ly = row(u), lz = row(f);
  int face = 0;
  double best = 2;
  auto test = [&](int v, int lo, int hi, int fLo, int fHi) {
    if (v > hi && v > 0) { const double t = double(hi) / v; if (t < best) { best = t; face = fHi; } }
    else if (v < lo && v < 0) { const double t = double(lo) / v; if (t < best) { best = t; face = fLo; } }
  };
  test(lz, box[5], box[4], 2, 1);  // +0xCC -> 2, +0xC8 -> 1
  test(ly, box[3], box[2], 4, 3);  // +0xC4 -> 4, +0xC0 -> 3
  test(lx, box[1], box[0], 5, 6);  // +0xBC -> 5, +0xB8 -> 6
  return face;
}

}  // namespace sarac::chase
