# 21 Dialog system, message windows and options

OpenSARAC: `core/dialog`, `game/ui`, `game/flow`. Byte-exact formats: `docs/formats/dialogs.md`, `fonts.md`,
`images.md`.

## 21.1 Dialogs
- Files `*.DLG` (German compiled `*.GL$`): a tag list, a head per element `id, x, y, w, h` (−1 = automatic), everything
  in 640×480. Elements: background `[`, mask `^` (8-bit picture, pixel value = element id), picture button `b/c`
  (pictures `<name>1D` normal, `1P` pressed), text button `d`, label `g/h`, input `{`, text box `i` (with a scroll bar
  `f`), combo `j`, picture `n`, animated title `l` (`.fl2`, top right in the cargo bay, money, autopilot, dormant mode,
  cameras, teleporter; 100 ms per frame, after the last frame on from frame 2; format `docs/formats/images.md`) etc.
- Placeholders in texts: `[st_playername]`, `[st_cityn]`, `Message<n>`, `???? Credits`.
- **Mouse**: with a mask → the element with the mask id under the mouse (visible, active); otherwise the first element in
  file order whose rectangle contains the point (it swallows the click even if it does nothing). Release goes to all.
  Picture button: press 0x1C, release over it 0x1D (trigger), outside 0x2D. No hover picture.
- **Text button**: background 0 → rectangle darkened (each channel − 4·effect), frame b px top/left white, bottom/right
  (128,128,128), swapped when pressed; text centred.
- **Events** to the handlers: 0x0D open, 0x10/0x11/0x12 draw (before/after the elements), 0x14/0x1D button, 0x15 end,
  0x16 command key, 0x17 timer, 0x19 focus loss, 0x1B mask region, 0x1C press, 0x25 input done, 0x26 list choice,
  0x28 double click, 0x2B/0x2C check box, 0x2D drag/drop, 0x2E refresh/answer, 0x3C/0x3D ok/cancel.
- Click sound KEYDIAL on every button. During a dialog at sea the world keeps running in the 200-ms timer (chapter 1).
- **Combo box**: label + arrow + hidden list; the arrow opens the list at ≥ 2 lines (every other element locked), a
  line choice/Return takes it (event 0x26), Esc closes.
- **Scroll bar**: value = first line + 1, range 1..max(1, lines − visible + 1); arrows at once and per timer tick, the
  track page-wise towards the mouse, drag the thumb; release over the arrows → min/max, over the track or outside → the
  value before dragging.

## 21.2 Message windows
- **OK window**: font 13, text red (255,0,0), split only at `\n`, margins 20/25, darkening 100 (black). Width =
  max(longest line, buttons) + 2·25, height = (2·lines − 1)·font height + 3·20 + button height; centred in the area of
  the caller (refinery/leaving (26,38,410,290); shipyard/goods store/dry dock (66,28,310,280); city (20,100,600,280);
  navigation/teleporter (70,100,370,275)); frame 1 px (0,200,0); buttons `DLG\G_OK` (1) and optionally `DLG\G_CANC` (2),
  30 px apart. Modal, only one at a time.
- **Yes/no window**: the same computation, text buttons (frame 2, height 1.5·font height, white text), centred on the
  screen, frame white/grey. Leaving the city: font 22, darkening 15, button width 80, text (16,252,220), "yes" 30 / "no"
  31. "Leave game" (region 80): text 85 "Are you sure?", font 22, darkening 100, width 100.
- **Message window at sea** (chapter 16): texts with a display time; questions with a yes/no key (Y/N, German J/N).

## 21.3 Fonts (`RESOURCE.RS$`)
| Id | File | Height | Use |
|---|---|---|---|
| 1 | font_x12.fnp | 12 | |
| 2 | fnt_xx09.fnp | 9 | HUD at 480 lines |
| 3 | fnt_xx08.fnp | 8 | HUD from 680 lines |
| 4 | sarac8a.faa | 8 | Socrates, sonar, messages |
| 5 | alienft.fn2 | 15 | alien line |
| 13 | arial13.fn2 | 13 | city labels, OK window |
| 21 | arial21s.fn2 | 21 | calibration |
| 22 | ft.faa | 21 | loading screens, yes/no |

Glyphs: character c → glyph c − 0x20 (cp1252, 224 characters). FN2: the most frequent glyph colour = text colour, other
colours stay.

## 21.4 Options (`OPTIONS.DLG`; main menu 3 or Alt O)
1 peripherals (`PERIPH.DLG`, chapter 17), 2 music & sound (`MUS_SOU.DLG`), 3 graphics (`GRAPHIC.DLG`), 50 back. (Page 4
MISCELL cannot be reached, the unit is always metres.)
- **Music & sound**: check boxes 17/34/51 (sound/music/master on), bars of 16 buttons each 18–33/35–50/52–67 (stage =
  id − 17/34/51; pictures `BAR1` on / `BAR2` off up to the stage, `BAR0` above), combo 16 sound setting "all"/
  "important"/"warning" (0 everything; 1 only sounds with flag 0x400; 2 only with 0x800). Flags: 0x1C00 ALARM, BLOW, HIT,
  TOODEEP, WARNING, SONICHIT, KEYDIAL, TORPWARN; 0x1400 TORPEDO, TELEPORT, DOCKON, MINEDROP, SONIC; otherwise 0. 81 ok,
  82 cancel (old values).
- **Graphics**: 2 detail level (low: ground textures on, object textures/light/effects/explosions off, mapping 2x,
  640×240, size 5; high: everything on, 640×480), check boxes 4 ground textures, 6 object textures, 8 light effects,
  10 visual effects, 12 explosions, 20 resolution (640×480/640×240/320×240), bar 31–35 screen size (640×480 only:
  (5 − n) times x+32, y+24, w−64, h−48 while w > 384). The mapping line is hidden. The city view forces textures.

## 21.5 `sarac.cfh` (0x9B bytes; another size → defaults, written anew)
Defaults: +0/+1 video mode 3, +2 detail 1, +6/+0xA/+0xE/+0x12/+0x16 ground/object textures, light, visual effects,
explosions 1, +0x1A mapping 0, +0x1E resolution 1 (byte), +0x1F size 5 (byte), +0x20 sound setting, +0x21/+0x25/+0x29
sound/music/master on, +0x2D/+0x31/+0x35 levels 12/12/12, +0x3D/+0x41/+0x45/+0x49/+0x4D stick/rudder/thrust/force
feedback/DirectInput, +0x59 1, +0x5D first start 1, +0x61 25000, +0x65..+0x97 key scheme name, +0x97 1.7f. Written
after every volume key and on ok in the option dialogs.

## 21.6 Help and overview screens
F1 main commands, F12 context-dependent help `DLG\HELP\<topic>.DLG`, F11 in the departments the item description from
`TRN\KLPHELP.GX$` (chapters 17.5, 10.5).

## 21.7 Rendering differences of the dialog system
OpenSARAC draws the dialogs pixel by pixel like the original where the formats allow it; deviations are listed with
their IDs in `docs/deviations.md` (rendering group).
