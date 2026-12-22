// SDL keys in the codes of the original input (DirectInput scan codes, modifier bits, WM_CHAR characters) and the joystick
// buttons queued as keys (docs/gameplay/17_input.md)
#pragma once

#include <SDL3/SDL.h>

namespace sarac {

int keyMods(SDL_Keymod m);
char cheatChar(SDL_Keycode k, SDL_Keymod m);
// joystick buttons 1..10 are queued like keys with the codes 0x64..0x6D (FUN_0048d960 / FUN_0048e350 ->
// KeyQueue_Push): here as key events with these otherwise unused scancodes
inline constexpr int kJoyScancode = 500;
inline bool isJoyScancode(SDL_Scancode sc) { return int(sc) >= kJoyScancode && int(sc) < kJoyScancode + 10; }
int dikCode(SDL_Scancode sc);

}  // namespace sarac
