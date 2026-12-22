// Minimal software rasterizer: perspective-correct textured triangles, z-buffer, depth fog.
// Own implementation (not a port); the original's renderer lives in Clip3d/Facet/Fogfacet.cpp.
#pragma once
#include <cstdint>
#include <vector>

#include "core/image.h"

namespace sarac {

struct Vec3 {
  float x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }

struct Camera {
  Vec3 pos;
  float yaw = 0, pitch = 0, roll = 0;  // radians; yaw 0 looks along +z
  float fovY = 1.0f;             // radians
  // projection of the original (FUN_0049ac50 / FUN_00483470): fixed focal length in pixels (DAT_006412a8/ac, 480 at
  // 640x480 = table 0x5c59c8) and projection centre (DAT_005fe954 / DAT_005fe958); 0 / < 0 = from fovY / the middle
  float focalPx = 0.0f;
  float centerX = -1.0f, centerY = -1.0f;
  float nearZ = 20.0f, farZ = 30000.0f;
  float fogStart = 3000.0f, fogEnd = 22000.0f;
  // added to the fog level everywhere (0..1): the original adds the view darkness (0..224 of 256) to every shade
  // level (FUN_0044fa30: DAT_006202a4 = DAT_00620374 + ..., FUN_0044fc60 / FUN_0044fd80: level >= 16 -> fog colour)
  float fogBias = 0.0f;
  // light facets (bitmap facet colour & DAT_00620370 != 0, FUN_0044fa30): second fog step DAT_006343a8 (2400 / 1100
  // per level instead of 900 / 400) and no view darkness; fog end = 16 levels of that step (0 = like the others)
  float fogEndLit = 0.0f;
};

struct RVertex {   // camera space position + texture coords (texels) + light 0..256
  Vec3 p;
  float u = 0, v = 0;
  float light = 256;
  int add = 0;     // texel brightening L * 0x841 (FUN_0057302f), taken from the first vertex
};

class Rasterizer {
 public:
  Rasterizer(int w, int h);
  void begin(const Camera& cam, uint16_t* fb, uint16_t fogColor);
  Vec3 toCamera(Vec3 world) const;  // world -> camera space (x right, y up, z forward)
  // world -> screen pixel; false if behind the near plane
  bool project(Vec3 world, int& sx, int& sy) const {
    const Vec3 c = toCamera(world);
    if (c.z < cam_.nearZ) return false;
    sx = int(cx0_ + c.x * focal_ / c.z);
    sy = int(cy0_ - c.y * focal_ / c.z);
    return true;
  }
  // Draws a triangle given in camera space. `tex` may be null (then `flat` colour is used).
  void triangle(const RVertex& a, const RVertex& b, const RVertex& c, const Image* tex, uint16_t flat);
  // Debug outline (FUN_00465960 between two projected points, raw colour, no fog, nothing drawn unless both are in
  // front of the near plane). The original draws it right after its object / ground facet, so only what is drawn later
  // (nearer) covers it: with the z-buffer a pixel is hidden where the stored depth is nearer than `occZ` (> 0), or for
  // occZ <= 0 nearer than the line's own depth minus a small tolerance **approximation** A187. Writes no z.
  void depthLine(Vec3 a, Vec3 b, uint16_t col, float occZ);
  // Optional id buffer (one byte per pixel): every written pixel gets `id` (region masks, picking).
  void setIdTarget(uint8_t* ids) { ids_ = ids; }
  void setId(uint8_t id) { id_ = id; }
  // bitmap operations of the original (facet +0x5C, FUN_00446e10 / FUN_00454820); none writes z, all use the raw texel:
  // Lighten (1, FUN_00573aa6): per channel t > d -> d = t - ((t - d) >> 2), texel 0 skipped, no fog;
  // Darken (2, FUN_005740fa): d > t -> d = t + ((d - t) >> 2), texel 0 skipped, no fog;
  // Light (3, LAB_00570052): a = texel & 0x1F, d = (d (128 - a) + 0xFFFF a) >> 7 per channel, then the fog of the pixel
  // (the background behind the cone is fogged again)
  enum class Blend { Opaque, Lighten, Darken, Light };
  void setBlend(Blend b) { blend_ = b; }
  void setLit(bool on) { lit_ = on; }  // light facet: Camera::fogEndLit, no fogBias
  // Point lights of the original (DAT_006202d0, at most 5, docs/gameplay/18_world_rendering.md): screen centre, radius (px), strength in
  // fog levels (I / 256 of the 0..1 range, I = 0x80 -> half), light position in camera space for the facing test.
  // A pixel's fog level drops by I (1 - d^2 / r^2) per light within r (FUN_00450210 / FUN_0044ff60, not below 0);
  // per triangle a light only acts when the cosine between the triangle normal (turned to the camera) and the
  // direction to the light is >= -0x4B000 / 1024^2 (FUN_0044ffb0). Light facets and blend modes are not affected.
  struct PointLight { float sx = 0, sy = 0, r = 0, strength = 0; Vec3 cam; };
  void setPointLights(const std::vector<PointLight>& l) { lights_ = l; }
  // DAT_005b1398 (FUN_0049a8e9): light support step of the span fillers by the screen width (640 -> 0x20, 800 ->
  // 0x28, 320 -> 0x14); OpenSARAC always shows 640 x 480
  void setSpanStep(int s) { spanStep_ = s; }
  // Headlight screen mask (DAT_00620390, FUN_0044fcb0): byte per 2x2 pixels of the view (x0, y0) added to the fog
  // level (0..255 = 0..16 levels) before the point lights; null = off. Not for light facets and blend modes.
  void setScreenMask(const std::vector<uint8_t>* m, int w2, int h2, int x0, int y0) {
    mask_ = m; maskW_ = w2; maskH_ = h2; maskX_ = x0; maskY_ = y0;
  }
  float focal() const { return focal_; }
  float centerX() const { return cx0_; }  // projection centre (DAT_005fe954 / DAT_005fe958)
  float centerY() const { return cy0_; }
  void resize(int w, int h) {  // I9 / A314: another screen size (the z buffer follows)
    if (w == w_ && h == h_) return;
    w_ = w;
    h_ = h;
    zbuf_.assign(size_t(w) * h, 0.0f);
  }
  int width() const { return w_; }
  int height() const { return h_; }

 private:
  struct SV { float x, y, iz, uz, vz, l; };
  int add_ = 0;
  void rasterize(const SV& a, const SV& b, const SV& c, const Image* tex, uint16_t flat);
  int w_, h_;
  int spanStep_ = 0x20;
  std::vector<float> rowIz_;  // 1/z per pixel of the current row (support points of the point lights)
  uint16_t* fb_ = nullptr;
  std::vector<float> zbuf_;
  Camera cam_;
  float cy_ = 1, sy_ = 0, cp_ = 1, sp_ = 0, cr_ = 1, sr_ = 0, focal_ = 1, cx0_ = 0, cy0_ = 0;
  uint16_t fog_ = 0;
  bool fogLutOk_ = false;
  uint8_t fogLut_[3][17][64] = {};  // FUN_0044f4e0 tables per channel (index = channel value)
  uint8_t* ids_ = nullptr;
  uint8_t id_ = 0;
  Blend blend_ = Blend::Opaque;
  bool lit_ = false;
  std::vector<PointLight> lights_;
  const std::vector<uint8_t>* mask_ = nullptr;
  int maskW_ = 0, maskH_ = 0, maskX_ = 0, maskY_ = 0;
  unsigned lightMask_ = 0;  // lights acting on the current triangle
  float lightAt(int x, int y) const;
  float fogLevel(float z) const;

 public:
  uint16_t fogMix(uint16_t c, float f) const;  // colour at fog level f (0..1) towards the fog colour of begin()
};

}  // namespace sarac
