// Standard MIDI files and a small General-MIDI software synthesizer (SDL-free). Used for SOUND\MENU.MID /
// SOUND\SUBMARIN.MID where the system has no GM synthesizer (Linux). The original plays the files through WINMM/MCI
// with the Windows GM synth; the waveforms here are an **approximation** (A143): one simple oscillator per GM family,
// percussion as noise/sine bursts.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sarac {

struct MidiEvent {
  double time = 0;  // seconds from the start (tempo map applied)
  uint8_t status = 0, a = 0, b = 0;
};

struct MidiSong {
  std::vector<MidiEvent> events;  // channel events of all tracks, sorted by time
  double length = 0;              // seconds (last event)
  int tracks = 0, division = 0;
};

// Parses format 0/1 files with ticks-per-quarter division; returns false on malformed data.
bool parseMidi(const std::vector<uint8_t>& data, MidiSong& out);

class MidiSynth {
 public:
  explicit MidiSynth(int rate = 44100) : rate_(rate) {}
  void load(MidiSong song) { song_ = std::move(song); restart(); }
  void restart();
  // renders `frames` stereo int16 frames; the song loops (Endlosschleife like the macOS / MCI players)
  void render(int16_t* out, int frames);
  float volume = 1.0f;
  int activeVoices() const { return int(voices_.size()); }
  double position() const { return t_; }

 private:
  struct Voice {
    int ch, note;
    double phase = 0, step = 0, age = 0, rel = -1;  // rel >= 0: released for rel seconds
    float vel = 0;
    bool drum = false;
    uint32_t noise = 1;
  };
  struct Channel { int program = 0, volume = 100, expression = 127, pan = 64; float bend = 0; };
  void handle(const MidiEvent& e);
  float sample(Voice& v, int program) const;
  MidiSong song_;
  std::vector<Voice> voices_;
  Channel ch_[16];
  size_t next_ = 0;
  double t_ = 0;
  int rate_;
};

}  // namespace sarac
