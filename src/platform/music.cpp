#include "platform/music.h"

#include <algorithm>

#if defined(__APPLE__) && !defined(OPENSARAC_SOFT_MIDI)
#include <AudioToolbox/AudioToolbox.h>
#elif defined(_WIN32) && !defined(OPENSARAC_SOFT_MIDI)
#include <windows.h>
#include <mmsystem.h>
#else
#include <SDL3/SDL.h>

#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>

#include "game/midi.h"
#endif

namespace sarac {

#if defined(__APPLE__) && !defined(OPENSARAC_SOFT_MIDI)
struct Music::Impl {
  MusicPlayer player = nullptr;
  MusicSequence seq = nullptr;
  void release() {
    if (player) {
      MusicPlayerStop(player);
      DisposeMusicPlayer(player);
      player = nullptr;
    }
    if (seq) {
      DisposeMusicSequence(seq);
      seq = nullptr;
    }
  }
};

Music::Music() : impl_(std::make_unique<Impl>()) {}
Music::~Music() { impl_->release(); }

void Music::stop() {
  impl_->release();
  current_.clear();
}

void Music::play(const std::string& path) {
  if (path == current_) return;
  stop();
  if (path.empty()) return;
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.c_str()),
                                                         CFIndex(path.size()), false);
  if (!url) return;
  bool ok = NewMusicSequence(&impl_->seq) == noErr &&
            MusicSequenceFileLoad(impl_->seq, url, kMusicSequenceFile_MIDIType, 0) == noErr;
  CFRelease(url);
  if (ok) {
    // loop every track
    UInt32 tracks = 0;
    MusicSequenceGetTrackCount(impl_->seq, &tracks);
    MusicTimeStamp longest = 0;
    for (UInt32 i = 0; i < tracks; ++i) {
      MusicTrack t;
      MusicTimeStamp len = 0;
      UInt32 sz = sizeof(len);
      if (MusicSequenceGetIndTrack(impl_->seq, i, &t) == noErr &&
          MusicTrackGetProperty(t, kSequenceTrackProperty_TrackLength, &len, &sz) == noErr)
        longest = std::max(longest, len);
    }
    for (UInt32 i = 0; i < tracks; ++i) {
      MusicTrack t;
      if (MusicSequenceGetIndTrack(impl_->seq, i, &t) != noErr) continue;
      MusicTrackLoopInfo loop{longest, 0};  // 0 = loop forever
      MusicTrackSetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, sizeof(loop));
    }
    ok = NewMusicPlayer(&impl_->player) == noErr && MusicPlayerSetSequence(impl_->player, impl_->seq) == noErr &&
         MusicPlayerPreroll(impl_->player) == noErr && MusicPlayerStart(impl_->player) == noErr;
  }
  if (!ok) {
    impl_->release();
    return;
  }
  current_ = path;
  applyVolume();
}

void Music::setVolume(float v) {
  volume_ = std::clamp(v, 0.0f, 1.0f);
  applyVolume();
}

void Music::applyVolume() {  // volume of the sequence's output unit (DLS synth -> default output)
  if (!impl_->seq) return;
  AUGraph graph = nullptr;
  if (MusicSequenceGetAUGraph(impl_->seq, &graph) != noErr || !graph) return;
  UInt32 n = 0;
  AUGraphGetNodeCount(graph, &n);
  for (UInt32 i = 0; i < n; ++i) {
    AUNode node;
    AudioComponentDescription d;
    AudioUnit unit = nullptr;
    if (AUGraphGetIndNode(graph, i, &node) != noErr || AUGraphNodeInfo(graph, node, &d, &unit) != noErr || !unit)
      continue;
    if (d.componentType == kAudioUnitType_Output)
      AudioUnitSetParameter(unit, kHALOutputParam_Volume, kAudioUnitScope_Global, 0, volume_, 0);
  }
}
void Music::update() {}
#elif defined(_WIN32) && !defined(OPENSARAC_SOFT_MIDI)
// Like the original (WINMM / MCI sequencer with the Windows GM synth). Looping: Poll restarts a stopped sequence.
struct Music::Impl {
  bool open = false;
  void close() {
    if (open) mciSendStringA("close opensarac_music", nullptr, 0, nullptr);
    open = false;
  }
};
Music::Music() : impl_(std::make_unique<Impl>()) {}
Music::~Music() { impl_->close(); }
void Music::stop() {
  impl_->close();
  current_.clear();
}
void Music::play(const std::string& path) {
  if (path == current_) return;
  stop();
  if (path.empty()) return;
  const std::string cmd = "open \"" + path + "\" type sequencer alias opensarac_music";
  if (mciSendStringA(cmd.c_str(), nullptr, 0, nullptr) != 0) return;
  impl_->open = true;
  mciSendStringA("play opensarac_music from 0", nullptr, 0, nullptr);
  current_ = path;
  applyVolume();
}
void Music::update() {
  if (!impl_->open) return;
  char mode[32] = {};
  if (mciSendStringA("status opensarac_music mode", mode, sizeof mode, nullptr) == 0 && std::string(mode) == "stopped")
    mciSendStringA("play opensarac_music from 0", nullptr, 0, nullptr);
}
void Music::setVolume(float v) {
  volume_ = std::clamp(v, 0.0f, 1.0f);
  applyVolume();
}
void Music::applyVolume() {  // MIDI mapper volume (both channels, 0..0xFFFF)
  const DWORD v = DWORD(volume_ * 0xFFFF);
  midiOutSetVolume(reinterpret_cast<HMIDIOUT>(static_cast<UINT_PTR>(MIDI_MAPPER)), v | v << 16);
}
#else
// No system GM synth (Linux etc.): own SMF player + simple synth (game/midi, **approximation** A143) on its own SDL
// audio stream.
struct Music::Impl {
  MidiSynth synth{44100};
  SDL_AudioStream* stream = nullptr;
  std::mutex mu;
  bool active = false;
  void close() {
    if (stream) SDL_DestroyAudioStream(stream);
    stream = nullptr;
    active = false;
  }
};
Music::Music() : impl_(std::make_unique<Impl>()) {}
Music::~Music() { impl_->close(); }
void Music::stop() {
  impl_->close();
  current_.clear();
}
void Music::play(const std::string& path) {
  if (path == current_) return;
  stop();
  if (path.empty()) return;
  std::ifstream f(path, std::ios::binary);
  const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  MidiSong song;
  if (!parseMidi(data, song)) return;
  impl_->synth.load(std::move(song));
  const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
  impl_->stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
      [](void* ud, SDL_AudioStream* st, int additional, int) {
        auto* im = static_cast<Music::Impl*>(ud);
        const int frames = additional / 4;
        if (frames <= 0) return;
        std::vector<int16_t> buf(size_t(frames) * 2);
        {
          std::lock_guard<std::mutex> lk(im->mu);
          im->synth.render(buf.data(), frames);
        }
        SDL_PutAudioStreamData(st, buf.data(), frames * 4);
      },
      impl_.get());
  if (!impl_->stream) return;
  impl_->active = true;
  SDL_ResumeAudioStreamDevice(impl_->stream);
  current_ = path;
  applyVolume();
}
void Music::update() {}
void Music::setVolume(float v) {
  volume_ = std::clamp(v, 0.0f, 1.0f);
  applyVolume();
}
void Music::applyVolume() {
  std::lock_guard<std::mutex> lk(impl_->mu);
  impl_->synth.volume = volume_;
}
#endif

}  // namespace sarac
