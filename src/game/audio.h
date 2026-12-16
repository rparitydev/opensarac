// Software sound mixer (SDL-free). Sound effects: SOUND\*.RAW, 8-bit unsigned mono 11025 Hz
// (docs/formats/sound.md). Pitch works like the original SetFrequency(factor*11025>>10).
#pragma once
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

// Indices of the original sound table @0x5B2028 (docs/formats/sound.md).
enum class Sfx {
  Alarm, Blow, Bubble, Engine2, Engine, Hit, Scratch, Torpedo, Shluse, Teleport, TooDeep, Docking, DockOn,
  MineDrop, EngStrain, ToEscape, FillTank, BlowTank, Warning, Beep, SonicHit, Sonic, KeyDial, TorpWarn,
  Thumper, ThumpHit, Count
};

// 3D sound without DirectSound3D (Mngr_snd.cpp FUN_00494d10, the original's own fallback; with hardware 3D the same
// parameters go to IDirectSound3DBuffer): position corrected by the travel time (rel - relVel * d / 33000), volume
// 0 mB up to minDist, -10000 * (d - min) / (max - min) up to maxDist, -10000 beyond; from behind (front . rel / d < 0)
// down to -500 mB; pan = 1500 * (rel . right) / horizontal length; frequency 11025 * (33000 - vr) / 33000 with the
// radial speed vr clamped to [-33000, 16500]. Units cm / cm/s, vectors of the listener unit length.
struct Spatial { int mB = 0, pan = 0; float freq = 1.0f; };
Spatial spatialize(const float rel[3], const float relVel[3], const float front[3], const float right[3], int minDist,
                   int maxDist);
// Channel volume v (1024 = 0 mB) of FUN_00495750 (4th argument): +0x24 = 10000 (v - 1024) / 1024 mB, v = 0 -> 0 mB.
// Only the HIT of FUN_004bf7b0 passes one: v = 0x310 without amount, 6 * amount + 0x34C below 30, else 0x400.
inline int channelMb(int v) { return v ? 10000 * (v - 1024) / 1024 : 0; }
inline int damageSoundVolume(int amount) { return amount == 0 ? 0x310 : amount < 30 ? amount * 0xB4 / 0x1E + 0x34C : 0x400; }

class Mixer {
 public:
  explicit Mixer(const Vfs& vfs, int outputRate = 44100);
  // Starts a sound; returns a handle (>0) or 0. pitch 1.0 = original speed.
  int play(Sfx s, float volume = 1.0f, float pitch = 1.0f, bool loop = false);
  void set(int handle, float volume, float pitch);
  void stop(int handle);
  bool playing(int handle);
  float voiceFreq(int handle);  // tests: frequency factor from spatialize() (1 = none)
  // 3D: listener (camera, FUN_004960b0) and positioned voices (FUN_00495e40 per object sound, FUN_00459830 Poll)
  struct Listener { float pos[3] = {0, 0, 0}, vel[3] = {0, 0, 0}, front[3] = {0, 0, 1}, right[3] = {1, 0, 0}; };
  void setListener(const Listener& l);
  int play3d(Sfx s, const float pos[3], float volume = 1.0f, bool loop = false);
  // vel = nullptr: like FUN_00495e40 without velocity the listener's is used (no Doppler)
  void setPosition(int handle, const float pos[3], const float vel[3] = nullptr);
  void setHeadRelative(int handle);  // back to a non-positioned voice (own sounds in the cabin view)
  int minDist(Sfx s) const { return size_t(s) < dist_.size() ? dist_[size_t(s)][0] : 300; }
  int maxDist(Sfx s) const { return size_t(s) < dist_.size() ? dist_[size_t(s)][1] : 500; }
  // Mixes `frames` stereo int16 frames (called from the audio thread).
  void mix(int16_t* out, int frames);
  int rate() const { return rate_; }
  float masterVolume = 0.8f;
  // sound setting DAT_0060f2a8 (sound dialog combo 16: 0 "Alle", 1 "Wichtig", 2 "Warnung"): FUN_00458f40 in all game
  // sound paths (FUN_00459510 / FUN_00459590 / FUN_00459690 / FUN_00459790)
  int filter = 0;
  static bool passes(Sfx s, int filter);

 private:
  struct Voice {
    int handle;
    const std::vector<uint8_t>* data;
    double pos, step;
    float vol;
    bool loop;
    int sfx = 0;
    bool positional = false;
    float at[3] = {0, 0, 0}, vel[3] = {0, 0, 0};  // world position / velocity
    bool ownVel = false;  // false: FUN_00495e40 without velocity takes the listener's (DAT_00640ca4) -> no Doppler
    float gainL = 1, gainR = 1, freq = 1;  // from spatialize()
  };
  void updateSpatial(Voice& v);
  Listener listener_;
  std::vector<std::array<int, 2>> dist_;  // min / max distance per sound (table 0x5B2028)
  std::vector<std::vector<uint8_t>> bank_;
  std::vector<Voice> voices_;
  std::mutex mu_;
  int rate_;
  int next_ = 1;
};

}  // namespace sarac
