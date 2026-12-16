#include "game/audio.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "core/vfs.h"

namespace sarac {
namespace {
const char* const kNames[] = {"ALARM22", "BLOW22",   "BUBBLE2C", "ENGIN2C",  "ENGINE22", "HIT22_C", "SCRATCH",
                              "TORPEDO", "SHLUSE",   "TELEPORT", "TOODEEP",  "DOCKING",  "DOCKON",  "MINEDROP",
                              "ENGSTRAI", "TOESCAPE", "FILLTANK", "BLOWTANK", "WARNING",  "BEEP",    "SONICHIT",
                              "SONIC",   "KEYDIAL",  "TORPWARN", "THUMPER",  "THUMPHIT"};
constexpr double kSourceRate = 11025.0;
}  // namespace

Spatial spatialize(const float rel0[3], const float relVel[3], const float front[3], const float right[3], int minD,
                   int maxD) {
  Spatial s;
  auto len = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
  const float d0 = len(rel0);
  float rel[3];
  for (int i = 0; i < 3; ++i) rel[i] = rel0[i] - relVel[i] * d0 / 33000.0f;  // travel time (FUN_00575edd(v, d, 33000))
  const float d = len(rel);
  if (d <= float(minD)) s.mB = 0;
  else if (d >= float(maxD)) s.mB = -10000;
  else s.mB = int(-10000.0f * (d - float(minD)) / float(maxD - minD));
  if (d > 0) {  // FUN_00553690: direction cosine * 1024 to the listener's front
    const int dot = int((rel[0] * front[0] + rel[1] * front[1] + rel[2] * front[2]) / d * 1024.0f);
    if (dot < -0x200) s.mB -= 500;
    else if (dot < 0) s.mB -= (-dot * 500) >> 9;
  }
  s.mB = std::max(s.mB, -10000);
  const float x = rel[0] * right[0] + rel[1] * right[1] + rel[2] * right[2];
  const float z = rel[0] * front[0] + rel[1] * front[1] + rel[2] * front[2];
  if (x != 0 || z != 0) s.pan = int(1500.0f * x / std::sqrt(x * x + z * z));  // ECX * 0x5DC / FUN_00576028
  float vr = 0;
  if (d > 0) vr = std::clamp((relVel[0] * rel[0] + relVel[1] * rel[1] + relVel[2] * rel[2]) / d, -33000.0f, 16500.0f);
  s.freq = (33000.0f - vr) / 33000.0f;  // moving apart -> lower (all object voices use the scaled branch, A142)
  return s;
}

Mixer::Mixer(const Vfs& vfs, int outputRate) : rate_(outputRate) {
  for (size_t i = 0; i < std::size(kNames); ++i) {
    auto d = vfs.read(std::string("SOUND\\") + kNames[i] + ".RAW");
    bank_.push_back(d ? std::move(*d) : std::vector<uint8_t>{});
    uint8_t e[32];  // sound table 0x5B2028: name, 1, minDist, maxDist, loop, volume, 0, 0
    std::array<int, 2> mm{300, 500};
    if (vfs.readExe(0x5B2028 + uint32_t(i) * 32, e, sizeof e)) {
      auto u = [&](int o) { return int(uint32_t(e[o]) | uint32_t(e[o + 1]) << 8 | uint32_t(e[o + 2]) << 16 | uint32_t(e[o + 3]) << 24); };
      mm = {u(8), u(12)};
    }
    dist_.push_back(mm);
  }
}

void Mixer::updateSpatial(Voice& v) {
  if (!v.positional) { v.gainL = v.gainR = 1; v.freq = 1; return; }
  float rel[3], rv[3];
  for (int i = 0; i < 3; ++i) {
    rel[i] = v.at[i] - listener_.pos[i];
    rv[i] = v.ownVel ? v.vel[i] - listener_.vel[i] : 0.0f;
  }
  const Spatial s = spatialize(rel, rv, listener_.front, listener_.right, minDist(Sfx(v.sfx)), maxDist(Sfx(v.sfx)));
  const float a = s.mB <= -10000 ? 0.0f : std::pow(10.0f, float(s.mB) / 2000.0f);  // millibel -> amplitude
  // DSBPAN: > 0 attenuates the left channel by pan mB, < 0 the right one
  v.gainL = a * (s.pan > 0 ? std::pow(10.0f, -float(s.pan) / 2000.0f) : 1.0f);
  v.gainR = a * (s.pan < 0 ? std::pow(10.0f, float(s.pan) / 2000.0f) : 1.0f);
  v.freq = s.freq;
}

void Mixer::setListener(const Listener& l) {
  std::lock_guard<std::mutex> lk(mu_);
  listener_ = l;
  for (Voice& v : voices_) updateSpatial(v);
}

int Mixer::play3d(Sfx s, const float pos[3], float volume, bool loop) {
  const int h = play(s, volume, 1.0f, loop);
  if (h) setPosition(h, pos);
  return h;
}

void Mixer::setPosition(int handle, const float pos[3], const float vel[3]) {
  std::lock_guard<std::mutex> lk(mu_);
  for (Voice& v : voices_)
    if (v.handle == handle) {
      v.positional = true;
      v.ownVel = vel != nullptr;
      for (int i = 0; i < 3; ++i) { v.at[i] = pos[i]; v.vel[i] = vel ? vel[i] : 0.0f; }
      updateSpatial(v);
    }
}

float Mixer::voiceFreq(int handle) {
  std::lock_guard<std::mutex> lk(mu_);
  for (const Voice& v : voices_)
    if (v.handle == handle) return v.freq;
  return 0;
}

void Mixer::setHeadRelative(int handle) {
  std::lock_guard<std::mutex> lk(mu_);
  for (Voice& v : voices_)
    if (v.handle == handle) { v.positional = false; updateSpatial(v); }
}

bool Mixer::passes(Sfx s, int filter) {
  // FUN_00458f40: level 0 plays everything; otherwise the code's flags (0x400 "important", 0x800 "warning"):
  // 0x1C00 = both, 0x1400 = important only, 0 = neither; unknown codes (THUMPER / THUMPHIT, 0x18 / 0x19) keep their
  // number as flags (neither)
  static const uint16_t kFlags[24] = {0x1C00, 0x1C01, 0,      0,      0, 0x1C05, 0,      0x1407, 0,      0x1409, 0x1C0A, 0,
                                      0x140C, 0x140D, 0,      0,      0, 0,      0x1C12, 0,      0x1C14, 0x1415, 0x1C16, 0x1C17};
  if (filter == 0) return true;
  const size_t i = size_t(s);
  const unsigned f = i < 24 ? kFlags[i] : unsigned(i);
  return filter == 1 ? (f & 0x400) != 0 : filter == 2 ? (f & 0x800) != 0 : false;
}

int Mixer::play(Sfx s, float volume, float pitch, bool loop) {
  const size_t i = size_t(s);
  if (i >= bank_.size() || bank_[i].empty()) return 0;
  if (!passes(s, filter)) return 0;
  std::lock_guard<std::mutex> lk(mu_);
  const int h = next_++;
  Voice v{h, &bank_[i], 0.0, kSourceRate * pitch / rate_, volume, loop};
  v.sfx = int(i);
  voices_.push_back(v);
  return h;
}

void Mixer::set(int handle, float volume, float pitch) {
  std::lock_guard<std::mutex> lk(mu_);
  for (Voice& v : voices_)
    if (v.handle == handle) {
      v.vol = volume;
      v.step = kSourceRate * pitch / rate_;
    }
}

void Mixer::stop(int handle) {
  std::lock_guard<std::mutex> lk(mu_);
  voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.handle == handle; }),
                voices_.end());
}

bool Mixer::playing(int handle) {
  std::lock_guard<std::mutex> lk(mu_);
  return std::any_of(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.handle == handle; });
}

void Mixer::mix(int16_t* out, int frames) {
  std::lock_guard<std::mutex> lk(mu_);
  for (int f = 0; f < frames; ++f) {
    float accL = 0, accR = 0;
    for (Voice& v : voices_) {
      const auto& d = *v.data;
      const size_t i = size_t(v.pos);
      if (i >= d.size()) continue;
      // linear interpolation between 8-bit unsigned samples
      const float a = (float(d[i]) - 128.0f) / 128.0f;
      const float b = (float(d[std::min(i + 1, d.size() - 1)]) - 128.0f) / 128.0f;
      const float t = float(v.pos - double(i));
      const float smp = (a + (b - a) * t) * v.vol;
      accL += smp * v.gainL;
      accR += smp * v.gainR;
      v.pos += v.step * double(v.freq);
      if (v.loop && v.pos >= double(d.size())) v.pos -= double(d.size());
    }
    out[2 * f] = int16_t(std::clamp(accL * masterVolume, -1.0f, 1.0f) * 32000.0f);
    out[2 * f + 1] = int16_t(std::clamp(accR * masterVolume, -1.0f, 1.0f) * 32000.0f);
  }
  voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
                               [](const Voice& v) { return !v.loop && v.pos >= double(v.data->size()); }),
                voices_.end());
}

}  // namespace sarac
