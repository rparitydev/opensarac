#include "game/midi.h"

#include <algorithm>
#include <cmath>

namespace sarac {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct Reader {
  const std::vector<uint8_t>& d;
  size_t p, end;
  bool ok = true;
  uint8_t u8() { if (p >= end) { ok = false; return 0; } return d[p++]; }
  uint32_t be(int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v = v << 8 | u8(); return v; }
  uint32_t var() {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const uint8_t c = u8();
      v = v << 7 | (c & 0x7F);
      if (!(c & 0x80)) break;
    }
    return v;
  }
};

}  // namespace

bool parseMidi(const std::vector<uint8_t>& data, MidiSong& out) {
  out = MidiSong{};
  Reader r{data, 0, data.size()};
  if (r.be(4) != 0x4D546864) return false;  // "MThd"
  const uint32_t hl = r.be(4);
  const int format = int(r.be(2)), ntrk = int(r.be(2)), div = int(r.be(2));
  r.p = 8 + hl;
  if (!r.ok || format > 1 || (div & 0x8000) || div == 0) return false;
  out.tracks = ntrk;
  out.division = div;
  struct Raw { uint64_t tick; int order; MidiEvent e; bool tempo; uint32_t usq; };
  std::vector<Raw> raw;
  int order = 0;
  for (int t = 0; t < ntrk && r.p + 8 <= data.size(); ++t) {
    if (r.be(4) != 0x4D54726B) return false;  // "MTrk"
    const uint32_t len = r.be(4);
    Reader tr{data, r.p, std::min(data.size(), r.p + len)};
    r.p += len;
    uint64_t tick = 0;
    uint8_t running = 0;
    while (tr.ok && tr.p < tr.end) {
      tick += tr.var();
      uint8_t st = tr.u8();
      if (st == 0xFF) {  // meta
        const uint8_t type = tr.u8();
        const uint32_t l = tr.var();
        if (type == 0x51 && l == 3) {
          const uint32_t usq = tr.be(3);
          raw.push_back({tick, order++, {}, true, usq});
        } else {
          tr.p += l;
        }
        if (type == 0x2F) break;
        continue;
      }
      if (st == 0xF0 || st == 0xF7) { tr.p += tr.var(); continue; }  // sysex
      uint8_t a;
      if (st < 0x80) { a = st; st = running; }  // running status
      else { running = st; a = tr.u8(); }
      if (st < 0x80) return false;
      const uint8_t hi = st & 0xF0;
      const uint8_t b = (hi == 0xC0 || hi == 0xD0) ? 0 : tr.u8();
      raw.push_back({tick, order++, {0, st, a, b}, false, 0});
    }
    if (!tr.ok) return false;
  }
  std::stable_sort(raw.begin(), raw.end(), [](const Raw& x, const Raw& y) { return x.tick < y.tick; });
  double sec = 0, usq = 500000;
  uint64_t last = 0;
  for (const Raw& e : raw) {
    sec += double(e.tick - last) * usq / 1e6 / div;
    last = e.tick;
    if (e.tempo) { usq = e.usq; continue; }
    MidiEvent m = e.e;
    m.time = sec;
    out.events.push_back(m);
  }
  out.length = sec;
  return !out.events.empty();
}

void MidiSynth::restart() {
  voices_.clear();
  for (Channel& c : ch_) c = Channel{};
  next_ = 0;
  t_ = 0;
}

void MidiSynth::handle(const MidiEvent& e) {
  const int ch = e.status & 0x0F;
  Channel& c = ch_[ch];
  switch (e.status & 0xF0) {
    case 0x90:
      if (e.b > 0) {
        if (voices_.size() >= 48) voices_.erase(voices_.begin());  // oldest voice out
        Voice v{ch, e.a};
        v.vel = float(e.b) / 127.0f;
        v.drum = ch == 9;
        v.step = 440.0 * std::pow(2.0, (e.a - 69) / 12.0) / rate_;
        v.noise = 0x1234567u ^ (uint32_t(e.a) * 2654435761u);
        voices_.push_back(v);
        break;
      }
      [[fallthrough]];
    case 0x80:
      for (Voice& v : voices_)
        if (v.ch == ch && v.note == e.a && v.rel < 0) v.rel = 0;
      break;
    case 0xB0:
      if (e.a == 7) c.volume = e.b;
      else if (e.a == 11) c.expression = e.b;
      else if (e.a == 10) c.pan = e.b;
      else if (e.a == 120 || e.a == 123) for (Voice& v : voices_) if (v.ch == ch && v.rel < 0) v.rel = 0;
      break;
    case 0xC0: c.program = e.a; break;
    case 0xE0: c.bend = float((int(e.b) << 7 | e.a) - 8192) / 8192.0f * 2.0f; break;  // +-2 semitones
    default: break;
  }
}

float MidiSynth::sample(Voice& v, int program) const {
  // envelope: 5 ms attack, decay towards a family sustain, 200 ms release
  const int fam = program / 8;
  const bool plucked = fam <= 1 || fam == 3 || fam == 4 || fam == 13;  // piano, chromatic, guitar, bass, percussive
  float env = float(std::min(1.0, v.age / 0.005));
  env *= plucked ? float(std::exp(-v.age * 1.8)) : float(0.7 + 0.3 * std::exp(-v.age * 4.0));
  if (v.rel >= 0) env *= float(std::max(0.0, 1.0 - v.rel / 0.2));
  const double ph = v.phase - std::floor(v.phase);
  float s;
  if (v.drum) {  // noise bursts; bass drums (35/36) as a falling sine
    if (v.note == 35 || v.note == 36) {
      s = float(std::sin(2 * kPi * v.phase * 0.25)) * float(std::exp(-v.age * 18.0));
    } else {
      v.noise = v.noise * 1664525u + 1013904223u;
      const float n = float(int32_t(v.noise) >> 8) / 8388608.0f;
      const double decay = (v.note == 42 || v.note == 44 || v.note == 46) ? 40.0 : 12.0;
      s = n * float(std::exp(-v.age * decay)) * 0.6f;
    }
    env = 1.0f;
  } else if (fam == 2 || fam == 8 || fam == 9) {  // organ, brass, reed: soft square
    s = float(std::tanh(3.0 * std::sin(2 * kPi * ph))) * 0.6f;
  } else if (fam == 3 || fam == 5 || fam == 6 || fam == 10 || fam == 11) {  // guitar, strings, ensemble, synth: saw
    s = float(2.0 * ph - 1.0) * 0.5f;
  } else if (fam == 4) {  // bass: triangle
    s = float(ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph);
  } else {  // piano, chromatic, pipe, others: sine + octave
    s = float(std::sin(2 * kPi * ph) * 0.8 + std::sin(4 * kPi * ph) * 0.2);
  }
  return s * env * v.vel;
}

void MidiSynth::render(int16_t* out, int frames) {
  const double dt = 1.0 / rate_;
  for (int f = 0; f < frames; ++f) {
    while (next_ < song_.events.size() && song_.events[next_].time <= t_) handle(song_.events[next_++]);
    if (!song_.events.empty() && next_ >= song_.events.size() && t_ > song_.length + 0.5) restart();  // loop
    float l = 0, r = 0;
    for (Voice& v : voices_) {
      const Channel& c = ch_[v.ch];
      const float g = float(c.volume) / 127.0f * float(c.expression) / 127.0f;
      const float s = sample(v, c.program) * g * 0.18f;
      const float pan = float(c.pan) / 127.0f;
      l += s * (1.0f - pan) * 1.4f;
      r += s * pan * 1.4f;
      v.phase += v.step * std::pow(2.0, double(c.bend) / 12.0);
      v.age += dt;
      if (v.rel >= 0) v.rel += dt;
    }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
                                 [](const Voice& v) { return v.rel > 0.2 || (v.drum && v.age > 1.0) || v.age > 12.0; }),
                  voices_.end());
    out[2 * f] = int16_t(std::clamp(l * volume, -1.0f, 1.0f) * 32000.0f);
    out[2 * f + 1] = int16_t(std::clamp(r * volume, -1.0f, 1.0f) * 32000.0f);
    t_ += dt;
  }
}

}  // namespace sarac
