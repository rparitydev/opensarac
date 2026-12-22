#include "platform/keys_sdl.h"

namespace sarac {

// held modifiers as in DAT_0063dc3c (FUN_0048f2b0 @0x48f383): bit 0 Ctrl, bit 1 Shift, bit 2 Alt
int keyMods(SDL_Keymod m) {
  return ((m & SDL_KMOD_CTRL) ? 1 : 0) | ((m & SDL_KMOD_SHIFT) ? 2 : 0) | ((m & SDL_KMOD_ALT) ? 4 : 0);
}

// the character Windows would deliver as WM_CHAR for a key (FUN_00464880 gets it from event type 2): printable keys
// of the layout, letters upper case with Shift / Caps Lock; Strg gives control characters and Alt WM_SYSCHAR - both
// never match a cheat word (**approximation** A188: the layout's key code instead of the composed character)
char cheatChar(SDL_Keycode k, SDL_Keymod m) {
  if ((m & (SDL_KMOD_CTRL | SDL_KMOD_ALT)) || k < 0x20 || k > 0x7e) return 0;
  if (k >= 'a' && k <= 'z' && (((m & SDL_KMOD_SHIFT) != 0) != ((m & SDL_KMOD_CAPS) != 0))) return char(k - 'a' + 'A');
  return char(k);
}

// SDL scan code -> DirectInput scan code (DIK_*, positional like the original key table DAT_005b50c8)
int dikCode(SDL_Scancode sc) {
  if (isJoyScancode(sc)) return 0x64 + (int(sc) - kJoyScancode);
  if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return 2 + (sc - SDL_SCANCODE_1);
  if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) return 0x3B + (sc - SDL_SCANCODE_F1);
  switch (sc) {
    case SDL_SCANCODE_ESCAPE: return 0x01; case SDL_SCANCODE_0: return 0x0B; case SDL_SCANCODE_MINUS: return 0x0C;
    case SDL_SCANCODE_EQUALS: return 0x0D; case SDL_SCANCODE_BACKSPACE: return 0x0E; case SDL_SCANCODE_TAB: return 0x0F;
    case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11; case SDL_SCANCODE_E: return 0x12;
    case SDL_SCANCODE_R: return 0x13; case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
    case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17; case SDL_SCANCODE_O: return 0x18;
    case SDL_SCANCODE_P: return 0x19; case SDL_SCANCODE_LEFTBRACKET: return 0x1A; case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
    case SDL_SCANCODE_RETURN: return 0x1C; case SDL_SCANCODE_LCTRL: return 0x1D; case SDL_SCANCODE_A: return 0x1E;
    case SDL_SCANCODE_S: return 0x1F; case SDL_SCANCODE_D: return 0x20; case SDL_SCANCODE_F: return 0x21;
    case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23; case SDL_SCANCODE_J: return 0x24;
    case SDL_SCANCODE_K: return 0x25; case SDL_SCANCODE_L: return 0x26; case SDL_SCANCODE_SEMICOLON: return 0x27;
    case SDL_SCANCODE_APOSTROPHE: return 0x28; case SDL_SCANCODE_GRAVE: return 0x29; case SDL_SCANCODE_LSHIFT: return 0x2A;
    case SDL_SCANCODE_BACKSLASH: return 0x2B; case SDL_SCANCODE_Z: return 0x2C; case SDL_SCANCODE_X: return 0x2D;
    case SDL_SCANCODE_C: return 0x2E; case SDL_SCANCODE_V: return 0x2F; case SDL_SCANCODE_B: return 0x30;
    case SDL_SCANCODE_N: return 0x31; case SDL_SCANCODE_M: return 0x32; case SDL_SCANCODE_COMMA: return 0x33;
    case SDL_SCANCODE_PERIOD: return 0x34; case SDL_SCANCODE_SLASH: return 0x35; case SDL_SCANCODE_RSHIFT: return 0x36;
    case SDL_SCANCODE_KP_MULTIPLY: return 0x37; case SDL_SCANCODE_LALT: return 0x38; case SDL_SCANCODE_SPACE: return 0x39;
    case SDL_SCANCODE_CAPSLOCK: return 0x3A; case SDL_SCANCODE_NUMLOCKCLEAR: return 0x45; case SDL_SCANCODE_SCROLLLOCK: return 0x46;
    case SDL_SCANCODE_KP_7: return 0x47; case SDL_SCANCODE_KP_8: return 0x48; case SDL_SCANCODE_KP_9: return 0x49;
    case SDL_SCANCODE_KP_MINUS: return 0x4A; case SDL_SCANCODE_KP_4: return 0x4B; case SDL_SCANCODE_KP_5: return 0x4C;
    case SDL_SCANCODE_KP_6: return 0x4D; case SDL_SCANCODE_KP_PLUS: return 0x4E; case SDL_SCANCODE_KP_1: return 0x4F;
    case SDL_SCANCODE_KP_2: return 0x50; case SDL_SCANCODE_KP_3: return 0x51; case SDL_SCANCODE_KP_0: return 0x52;
    case SDL_SCANCODE_KP_PERIOD: return 0x53; case SDL_SCANCODE_NONUSBACKSLASH: return 0x56; case SDL_SCANCODE_F11: return 0x57;
    case SDL_SCANCODE_F12: return 0x58;
    // extended keys (E0 prefix): the window procedure FUN_0045bb60 keeps lParam bits 16..23 only, so they share the
    // code of their numpad / main block twin (arrows = Num 8/4/6/2, Num Enter = Enter, right Ctrl/Alt = left)
    case SDL_SCANCODE_KP_ENTER: return 0x1C; case SDL_SCANCODE_RCTRL: return 0x1D; case SDL_SCANCODE_KP_DIVIDE: return 0x35;
    case SDL_SCANCODE_RALT: return 0x38; case SDL_SCANCODE_HOME: return 0x47; case SDL_SCANCODE_UP: return 0x48;
    case SDL_SCANCODE_PAGEUP: return 0x49; case SDL_SCANCODE_LEFT: return 0x4B; case SDL_SCANCODE_RIGHT: return 0x4D;
    case SDL_SCANCODE_END: return 0x4F; case SDL_SCANCODE_DOWN: return 0x50; case SDL_SCANCODE_PAGEDOWN: return 0x51;
    case SDL_SCANCODE_INSERT: return 0x52; case SDL_SCANCODE_DELETE: return 0x53;
    default: return 0;
  }
}

}  // namespace sarac
