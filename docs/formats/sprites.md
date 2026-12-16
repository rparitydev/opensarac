# Animated sprites `.BI$` (explosion, blood, clouds) – confirmed

Files (7): `OBJECT\EXPL\EXPL.BI$` (800, 21 frames `yexpl000..020`), `LOWEXPL.BI$` (800, 14 frames
`OBJECT\EXPL\d00..d13`), `BLEXPL.BI$` (600, 10 frames `yblue00..09`), `AREXP_F.BI$`/`AREXP_FI.BI$` (600, 1 frame
`yblue03`), `OBJECT\BLOOD\BLOOD.BI$` (500, 21 frames `yblod000..020`), `OBJECT\CLOUD\CLOUD.BI$` (150, 5 frames
`ybbb00..04`).

## Format (loader `FUN_00494470`, cache `FUN_00492b70`)
- Encrypted text file: the first number = size in cm (+0x14, default sprite size), then up to 100 image names (+0x1C
  count, +0x20 table). Names without `\` are relative to the directory of the `.bi` file; images via `FUN_00492d00`.
- Software version: `Y*.CLZ` (RGB565, black background with a soft glow). `X*.CLZ`/`Z*.BLZ` (8 bit) lie next to them –
  probably for the 3D/Glide versions (**unconfirmed**).

## Sprite object (`FUN_0052b1f0`, base `FUN_0046c950`, vtable `0x5957bc`)
- Parameters: file, position, frame time (+0x9C, ms), +0x3C light flag (point light `FUN_0052b5c0` → `FUN_0044fdf0`;
  every explosion 1, clouds/blood 0), size (+0x94, 0 = size from the file), bitmap operation, sound.
- Tick `FUN_0052b350`: +0x8C += 20; after the frame time the next frame (+0x9E), removed after the last frame.
- Drawing `FUN_0052b400` → `FUN_004b1c50`: a camera-facing polygon through the facet renderer (`FUN_00446d70`). The
  facet is global (base 0x635900): +0x50 image, +0x5C bitmap operation = sprite +0x84 (constructor parameter), +0x20
  colour = RGB(0, 0, 255) for light sprites (+0x3C), otherwise 0. A light sprite is therefore a light facet
  (`& DAT_00620370`, see `ob_objects.md`). Operations according to every caller (asm): `expl.bi`/`blexpl.bi` 1
  (lighten `FUN_00573aa6`), `lowexpl.bi` 0 (copy with key colour 0, fog), `blood.bi` 2 (darken `FUN_005740fa`;
  `FUN_0052c5f0` callers 0x47ff81/0x5436ab), `cloud.bi` 0 (cloud constructor `FUN_0052c060` p9).
- Constructors: `FUN_0052b1f0`(file, position*, frame ms, light, size, operation, sound), `FUN_0052b0f0`(file, x, y, z,
  frame ms, light, size, operation, sound), cloud `FUN_0052c060`(file, x, y, z, frame ms, light, maximum rise +0xA0,
  size, operation, +0xC0, sound), blood `FUN_0052c5f0`(file, position, frame ms, direction*, +0xAC, +0xB0, size,
  operation, sound).
- The tick `FUN_0052b350` first calls vtable +0x34 (emission, counter +0x90, 0 in the constructor → at once):
  base 0x5957bc and rising sprite 0x5958bc `FUN_0052b480`: `cloud.bi` at position + rand(−s/2, s/2) per axis, 250 ms,
  size s/3, rise 2500, next after rand(140, 200) ms (s = +0x94, 0 → image size; `DAT_005dade4` fixed 1).
  Shredded animal 0x5957fc `FUN_0052bae0`: `blood.bi` at position + rand(−2s/3, 2s/3), 100 ms, +0xAC 2500, size s,
  darken, next after rand(100, 160) ms. Cloud 0x59587c and blood 0x5959ac: +0x34 = `FUN_00403330` (nothing).
- Cloud (`FUN_0052c200`): +0xA4 += +0xA8 up to +0xA0, y += +0xA4·20/1000 per tick, plus direction +0xB4..BC ·
  (+0xB0·20/1000) >> 10 (every caller passes +0xB0 = 0). +0xA8 = +0xA0·20/(frames·frame ms). +0xC0 is never read.
  Callers: own smoke `FUN_004bac10` and `FUN_00521c60` (250 ms, 2500, size 300), debris `FUN_0052c890` (size 90),
  torpedo bubble trail `FUN_0052c120` (position*) from `FUN_005244d0`/`FUN_00524960`/`FUN_00529840`: +0x220 += 20,
  from 100 ms at position + direction·(box minZ +0xCC − 100) >> 10, 200 ms, rise 500, size 70; engine bubbles
  `FUN_00520a20` (asm 0x521726/0x521759: two `cloud.bi` per trigger via `FUN_0052c120`, 250 ms, rise 1000, size 100):
  only with +0x19C ≠ 0; +0x194 += 20, +0x198 += speed +0x154·20/1000; triggered at +0x198 ≥ rand(60, 100) or +0x194 ≥
  200 ms (then both 0; +0x19C = 0 → both 0). Points (x side, y up, z front, >> 10): SARAC (0x4E22/0x2711, +0x19C =
  engine on) `EnginesForward`, with thrust +0x15C < 0 `EnginesBackward` (ship class +0xE4/+0xFC → object
  +0x1C8/+0x1E0, `FUN_00525f30`), z − speed/20; MAAT (`FUN_0046cbd0`: +0x19C = 1, (±423, −102, −40),
  z − `DAT_005b753c`(500)/10, speed +0x154 stays 0 → every 200 ms); transporters (±593, −233, −233, z − speed/10)
  never set +0x19C. Sparks (+0x200, `FUN_004bac10` cabin / `FUN_00521c60` outside, same places as the smoke):
  `blexpl.bi`, 50 ms, light 1, rise 0, size 100, lighten, then `FUN_004c5800`: +0xB0 = speed of the SARAC, +0xB4..BC =
  its forward row (drifts along); the next after rand(20, 30) ms. Only source: the anti-artefact weapon →
  `FUN_00535790` (+0x200 = 3000).
- Frame change (`FUN_0052b350`): light sprites (vtable +0x38, not the cloud class) trigger `FUN_00549210(pos, 5000)`
  when reaching 400 ms (lying mines < 5000 cm explode, `docs/gameplay/07_weapons.md`).
- Shredded animal `FUN_0052ba40` (vtable 0x5957fc): the draw method is `ret` → an invisible `expl.bi` (200 ms, size
  radius/2, operation 0) that only acts as a point light (asm 0x481123).

## Use
| Event | Sprite | Function |
|---|---|---|
| torpedo/explosion damage | `expl.bi` (graphics option `DAT_0060f29e` = 0 → `lowexpl.bi`), 100 ms | `FUN_00542d20`, `FUN_00542ef0` |
| mines | `expl.bi`/`lowexpl.bi`, 100 ms | `FUN_005223e0`, `FUN_005226e0`, `FUN_00522a90`, `FUN_005494d0`, `FUN_00549940` |
| destruction of the SARAC | `expl.bi`/`lowexpl.bi`, 100 ms | `FUN_004be760` |
| shredded animal | `expl.bi` | `FUN_0052ba40` |
| blood | `blood.bi`, 100 ms, size object radius·3 (or 200 ms / radius/10+50) | `FUN_00543460`, `FUN_0047fc80` |
| clouds/bubbles | `cloud.bi` (size 0xFA, rising) | `FUN_004bac10`, `FUN_00521c60`, `FUN_0052c890` |
| tower/object hits | `blexpl.bi` | `FUN_00521c60`, `FUN_005233f0`, `FUN_00529840` |

## OpenSARAC
`core/sprite.*` (`loadBi`), `World::spawnEffect`/`drawEffects`; blend mode per sprite as in the original
(`Effect::op`, rasterizer `Lighten`/`Darken`/keyed `Opaque` with light facet); emission and rising as in the original
(`Effect::emit`). Used for torpedo/mine explosions, destruction, shredded animals, blood on every hit, clouds after the
blast wave emitter (`FUN_00533850`, +0x1F8 = 1000 ms, around the own SARAC, A118). Graphics option "explosions off" →
`lowexpl.bi`. Not yet: movement of the blood, sparks (`blexpl.bi`, +0x200).
