# Sound

## Effects `SOUND\*.RAW` (26 files) — **likely** (confirm by listening)
Headerless PCM: **8-bit unsigned, mono, 11025 Hz**. Evidence: the DirectSound init `FUN_00495280` sets the format
(`nSamplesPerSec = 0x2B11`, then mono/8 bit for secondary buffers). The playback frequency may be modulated per sound:
`SetFrequency(factor * 11025 >> 10)` (`FUN_004950b0`, factor 1024 = normal; e.g. engine speed). 3D position/velocity
via DirectSound3D. Export: `tools/export_sounds.py out/raw/SOUND out/wav`.

### Sound table in SARAC.EXE at VA 0x5B2028 (entries of 8 dwords)
`char* name, 1, minDist, maxDist, loop, volume(100), 0, 0`

| Index | File | min | max | loop |
|---|---|---|---|---|
| 0 | ALARM22 | 300 | 500 | 0 |
| 1 | BLOW22 | 2000 | 40000 | 0 |
| 2 | BUBBLE2C | 2000 | 30000 | 1 |
| 3 | ENGIN2C | 1000 | 30000 | 1 |
| 4 | ENGINE22 | 300 | 30000 | 1 |
| 5 | HIT22_C | 300 | 500 | 0 |
| 6 | SCRATCH | 1000 | 30000 | 0 |
| 7 | TORPEDO | 300 | 10000 | 0 |
| 8 | SHLUSE | 300 | 10000 | 0 |
| 9 | TELEPORT | 300 | 500 | 0 |
| 10 | TOODEEP | 300 | 500 | 0 |
| 11 | DOCKING | 300 | 10000 | 0 |
| 12 | DOCKON | 300 | 10000 | 0 |
| 13 | MINEDROP | 300 | 10000 | 0 |
| 14 | ENGSTRAI | 300 | 30000 | 0 |
| 15 | TOESCAPE | 300 | 30000 | 0 |
| 16 | FILLTANK | 300 | 30000 | 0 |
| 17 | BLOWTANK | 300 | 30000 | 0 |
| 18 | WARNING | 300 | 500 | 0 |
| 19 | BEEP | 300 | 500 | 0 |
| 20 | SONICHIT | 300 | 500 | 0 |
| 21 | SONIC | 300 | 10000 | 0 |
| 22 | KEYDIAL | 2000 | 40000 | 0 |
| 23 | TORPWARN | 300 | 500 | 1 |
| 24 | THUMPER | 300 | 10000 | 0 |
| 25 | THUMPHIT | 300 | 10000 | 0 |

### Triggers (callers of `FUN_00459590` object sound (EDX code), `FUN_00459790` without object, `FUN_00459690` submarine)
| Sound | Trigger in the original |
|---|---|
| KEYDIAL (22) | `FUN_00459cb0` – click of every dialog handler (179 calls) |
| BEEP | weapon choice `FUN_00410630`, harvest cursor `FUN_00442600/660`, cockpit mode `FUN_005329a0`, catch `FUN_00537e60`, beam `FUN_00536850` |
| BLOW22 | explosion sprites (`FUN_0052b1f0` and others) |
| BLOWTANK / FILLTANK | start of rising `FUN_004bdf80` / sinking `FUN_004be020` (only while +0x2EC/+0x2F0 are still 0); no stop in the original (the propulsion model `FUN_004bca30` plays no sound) – OpenSARAC fades out (A193) |
| SHLUSE | gate animation `FUN_005349f0` / `FUN_00534aa0` |
| DOCKON | docking device `FUN_004bef40` |
| ENGSTRAI | `Player_Tick` 0x4b7a92: stopped by an object (speed 0) with thrust +0x15C > 10 |
| DOCKING | `Player_Tick` 0x4b780e: `FUN_004c4160(+0x3EC)` true and `DAT_005dbd40 & 2` = 0 → stop `FUN_004bc9f0` (meaning **open**) |
| WARNING | `Player_Tick` 0x4b6891: timer +0x278 runs out (−20 per tick, +0x270 = 0); 0x4b69d8: `DAT_00643be4` = 1 and +0x29C = 0 (**open**); `FUN_0043a880` |
| SCRATCH | `Player_Tick` 0x4b9193 (ground contact) |
| HIT22_C / SONICHIT | damage `FUN_004bf7b0`, outpost gun |
| MINEDROP | mine launchers, dropping `FUN_00521ab0` |
| TORPEDO | every launcher, MAAT, tower |
| SONIC | blast wave emitter `FUN_00558fb0` |
| TOESCAPE | destruction `FUN_004be760` |
| TOODEEP | depth damage `FUN_004bf650` |
| TELEPORT | `FUN_004bb610`, `FUN_00531580` (not the teleport itself) |
| THUMPER / THUMPHIT | anti-artefact weapon `FUN_00559f30` / `FUN_004a9160` |
| ENGIN2C | poll (code 3, frequency 0x2E7 + rand(100)) |

### 3D sound
- `FUN_00459830` poll (every tick): listener = camera (`FUN_004960b0`: position `DAT_006428e4`, front/up/right); every
  object voice (channels `DAT_00634478`, per object + code) gets the object position (+0x74) and velocity (+0x160;
  `FUN_00495e40`). The player's own sounds in the cabin views (`DAT_00634450` ≠ 3/10/11/12) have no position, except
  code 3 (ENGIN2C, offset to the camera, frequency 0x2E7 + rand(100)).
- With DirectSound3D (`DAT_005c4a04`) the values go to IDirectSound3DBuffer/Listener (`FUN_00496150`, orientation
  ·1/1024); without 3D `FUN_00494d10` computes them itself:
  - rel = source − listener, relV = vSource − vListener; rel −= relV · |rel| / 33000 (travel time, 330 m/s),
    d = |rel|.
  - Volume: d ≤ min → 0 mB; d ≥ max → −10000; otherwise −10000 · (d − min) / (max − min); behind the listener
    (direction cosine·1024 to front < 0): down to −0x200 proportionally −500·k/512, below that −500; + channel volume
    +0x1C, limits [−10000, 0].
  - Pan = 1500 · (rel·right) / length (DSBPAN, ±15 dB).
  - Frequency: vr = relV·rel / d (> 0 = moving apart), clamped to [−33000, 16500]; without a pitch factor
    11025·(33000 + vr)/33000, with factor f (channel +0x20) 11025·f·(33000 − vr)/(33000·1024). Every object voice has
    the factor set (playback `FUN_00495750` 3rd argument 0x400, poll 0x400 or code 3 0x2E7 + rand(100)); the branch
    without the factor only concerns voices without an object, whose position/velocity is the listener's (relV = 0) –
    so "moving apart = lower" always applies (A142).
  - Velocity: `FUN_00495e40` without a vector takes the listener's (`DAT_00640ca4`) → no Doppler; the poll passes
    +0x160 only for the types 0x2711, 0x271E (MAAT – there +0x160 stays 0, only the constructor writes it) and 0x4E22
    (player); every object voice follows the object position +0x74 every frame.
  - Channel volume (+0x24, 4th argument v of `FUN_00495750`): 10000·(v − 1024)/1024 mB, v = 0 → 0 mB. Every caller
    passes 0 except HIT in `FUN_004bf7b0` (player vtable +0x48): v = 0x310 without amount, 6·amount + 0x34C below 30,
    otherwise 0x400; there also type 5 → SONICHIT, type 0x10 → HIT (0 mB), type 0 → no sound.
- OpenSARAC: `spatialize()` + `Mixer::setListener/play3d/setPosition` (stereo mix; without velocity no Doppler). World:
  listener = camera; sounds of the player object (`World::playOwn`: torpedo/mine launch, ENGSTRAI, SCRATCH, HIT/SONICHIT
  per damage, SONIC, DOCKON, BEEP, engine/bubbles) follow the SARAC with its velocity in the outside views and have no
  position in the cabin views; police sounds follow the boat (velocity 0); mine, explosion, gate and wreck sounds play
  at their position; sounds without an object (WARNING, TOODEEP, TOESCAPE, ALARM, TORPWARN) have no position.

## Music `SOUND\MENU.MID`, `SOUND\SUBMARIN.MID`
Standard MIDI files (loose in the game directory, not in the archive). The original plays them via WINMM/MCI.

## Implementation in OpenSARAC
- `src/game/audio.*`: software mixer (SDL-free), linear interpolation, pitch per voice, loops. Engine loop `ENGINE22`
  (pitch ~ speed), `BUBBLE2C` from 15 % speed, `SCRATCH` on ground contact, `BEEP` on menu clicks, `KEYDIAL` on text
  input.
- `src/platform/music.*`: MIDI in an endless loop, `MENU.MID` in the front end, `SUBMARIN.MID` at sea. macOS:
  AudioToolbox `MusicPlayer` (built-in DLS synth); Windows: MCI sequencer like the original (`winmm`, loop via
  `status … mode`, volume `midiOutSetVolume`); otherwise (Linux, or the CMake option `OPENSARAC_SOFT_MIDI`): own SMF
  parser + simple GM synth `src/game/midi.*` on its own SDL audio stream (A143).
- Listening test: effects as WAV with `tools/export_sounds.py out/raw/SOUND out/wav`; synth sound with
  `opensarac --midi-wav SOUND/MENU.MID out/menu.wav [seconds]`.
