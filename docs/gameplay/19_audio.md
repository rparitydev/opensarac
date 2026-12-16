# 19 Audio: sounds, 3D sound, music

OpenSARAC: `game/audio.*`, `platform/music.*`, `game/midi.*`. Format: `docs/formats/sound.md`.

## 19.1 Sound files
`SOUND\*.RAW`: headerless PCM, 8 bit unsigned, mono, 11025 Hz. Pitch per voice: `f·11025 >> 10` (f = 1024 normal).

| # | File | min cm | max cm | Loop | Trigger |
|---|---|---|---|---|---|
| 0 | ALARM22 | 300 | 500 | – | warning lamp/alarm (chapter 16) |
| 1 | BLOW22 | 2000 | 40000 | – | explosion sprites |
| 2 | BUBBLE2C | 2000 | 30000 | yes | bubbles (ground bubbles, travel) |
| 3 | ENGIN2C | 1000 | 30000 | yes | own engine (frequency factor 0x2E7 + rand(100)) |
| 4 | ENGINE22 | 300 | 30000 | yes | engines of other vehicles |
| 5 | HIT22_C | 300 | 500 | – | hit (damage) |
| 6 | SCRATCH | 1000 | 30000 | – | ground contact |
| 7 | TORPEDO | 300 | 10000 | – | launch (all launchers, MAAT, tower) |
| 8 | SHLUSE | 300 | 10000 | – | city gate opens/closes |
| 9 | TELEPORT | 300 | 500 | – | teleport cross-fade |
| 10 | TOODEEP | 300 | 500 | – | depth damage |
| 11 | DOCKING | 300 | 10000 | – | refinery docking stop |
| 12 | DOCKON | 300 | 10000 | – | docking device |
| 13 | MINEDROP | 300 | 10000 | – | mine/drop/burst emitter |
| 14 | ENGSTRAI | 300 | 30000 | – | stopped by an object at thrust > 10 |
| 15 | TOESCAPE | 300 | 30000 | – | destruction/capsule |
| 16 | FILLTANK | 300 | 30000 | – | start of sinking |
| 17 | BLOWTANK | 300 | 30000 | – | start of rising (OpenSARAC: faded out after rising ends, A193) |
| 18 | WARNING | 300 | 500 | – | end of silent running, dormant mode |
| 19 | BEEP | 300 | 500 | – | weapon choice, harvest cursor, cockpit mode, catch, beam |
| 20 | SONICHIT | 300 | 500 | – | hit type 5 (sonic) |
| 21 | SONIC | 300 | 10000 | – | blast wave emitter |
| 22 | KEYDIAL | 2000 | 40000 | – | click of every dialog button |
| 23 | TORPWARN | 300 | 500 | yes | torpedo warning |
| 24 | THUMPER | 300 | 10000 | – | anti-artefact weapon |
| 25 | THUMPHIT | 300 | 10000 | – | its hit |

Hit volume v (HIT): without an amount 0x310, amount < 30 → `6·amount + 0x34C`, otherwise 0x400; channel level
`10000·(v − 1024)/1024` mB (v = 0 → 0 mB).

## 19.2 3D sound (every tick)
Listener = camera (position, front/up/right). Object voices follow the object position; own sounds in cabin views have
no position (except the engine). Without DirectSound3D:
- `rel = source − listener`, `relV = vSource − vListener`; `rel −= relV·|rel|/33000` (propagation 330 m/s), `d = |rel|`.
- Volume: `d ≤ min → 0 mB`, `d ≥ max → −10000`, otherwise `−10000·(d − min)/(max − min)`; behind the listener (cosine·
  1024 < 0) down to −0x200 proportionally `−500·k/512`, below −500; + channel level, limited to [−10000, 0].
- Pan = `1500·(rel·right)/|rel|` (±15 dB).
- Frequency: `vr = relV·rel/d`, limited to [−33000, 16500]; `11025·f·(33000 − vr)/(33000·1024)`. Speed only for the
  SARAC/transporter, otherwise no Doppler.

## 19.3 Music
`SOUND\MENU.MID` in the front end (menus, cities), `SOUND\SUBMARIN.MID` at sea, each in an endless loop (standard MIDI,
loose files). Levels: music/sound 16 steps each (default 12), master switch; level → mixer `min + (max − min)·step/16`.
Keys: chapter 17 (commands 77–80); options chapter 21.
