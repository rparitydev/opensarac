// MIDI music playback (SOUND\MENU.MID in menus, SOUND\SUBMARIN.MID at sea).
// macOS: AudioToolbox MusicPlayer with the built-in DLS synth (no extra files needed).
// Windows: MCI sequencer like the original. Other platforms (Linux): own SMF player + simple synth (game/midi, A143).
#pragma once
#include <memory>
#include <string>

namespace sarac {

class Music {
 public:
  Music();
  ~Music();
  // Plays a .MID file (looping); same file -> no restart. Empty path stops.
  void play(const std::string& path);
  void stop();
  void update();  // once per frame (Windows: restart the finished sequence = loop)
  void setVolume(float v);  // 0..1 (options "Musiklautstärke" x "Gesamtlautstärke")

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::string current_;
  float volume_ = 1.0f;
  void applyVolume();
};

}  // namespace sarac
