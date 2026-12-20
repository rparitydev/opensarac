// OpenSARAC – SDL3 front end.
//
//   opensarac [--data <game dir>] [--lang en|de|ja]    start the game front end (default); the game directory:
//                                                       core/game_install.h (--data, OPENSARAC_DATA, user config)
//   opensarac --viewer                                  asset viewer (←/→, PgUp/PgDn, Home)
//   opensarac --shot <file.bmp> [--state <name>]        headless: render one frame of a front-end
//             state (intro, codename, mainmenu, credits, titles, selectcity, briefing, world)
//   opensarac --shot <file.bmp> --asset <name>          headless: render one asset
//   --pose cx,cz,height,yaw,pitch                       submarine pose (cells, units, degrees)
//   --view cockpit|external|forward|seraphim  --sim <s>   view and headless test drive (full throttle)
//   --sonarview n                                     Alt+S n times (2: relief off, light cones of the SARAC)
//   --school                                          SARAC 15 m in front of the nearest school (picture check)
//   --damage N  (with --state drydock|shop|city: apply N damage points first)
//   --clicks "x,y;x,y"  --mouse x,y                      headless UI interaction before the screenshot
//   opensarac --midi-wav <in.mid> <out.wav> [s]         render a MIDI file with the built-in synth (listening test)
//   opensarac --connect <ip:port> [--name <player>] [--arena n]  Multiplayer: "Spiel" in the main menu connects to the
//                                                       sarac_server (NET_ENT.DLG) with the agent name and the game
//                                                       chosen in CODENAME, then plays online
// F: fullscreen. Rendering: 640x480 RGB565 framebuffer like SARAC.EXE, scaled with letterboxing.
#include <ctime>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "net/message.h"
#include "opensarac_version.h"
#include "core/edition.h"
#include "core/game_install.h"
#include "core/own_texts.h"
#include "core/image.h"
#include "core/vfs.h"
#include "game/hud.h"
#include "game/keymap.h"
#include "game/keyhelp.h"
#include "game/midi.h"
#include "game/flow.h"
#include "game/cargo.h"
#include "game/cheats.h"
#include "game/socrates.h"
#include "game/ui.h"
#include "game/world.h"
#include "net/address.h"
#include "net/client.h"
#include "net/game_bridge.h"
#include "platform/music.h"

namespace fs = std::filesystem;
using namespace sarac;

namespace {
constexpr int kW = kScreenW, kH = kScreenH;

bool writeBmp(const std::string& path, const std::vector<uint16_t>& fb) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const uint32_t rowBytes = kW * 3, size = 54 + rowBytes * kH;
  uint8_t h[54] = {'B', 'M'};
  auto put32 = [&](int o, uint32_t v) { for (int i = 0; i < 4; ++i) h[o + i] = uint8_t(v >> (8 * i)); };
  put32(2, size); put32(10, 54); put32(14, 40); put32(18, kW); put32(22, kH);
  h[26] = 1; h[28] = 24;
  put32(34, rowBytes * kH); put32(38, 0xB13); put32(42, 0xB13);  // FUN_00485210: 2835 px/m
  std::fwrite(h, 1, 54, f);
  std::vector<uint8_t> row(rowBytes);
  for (int y = kH - 1; y >= 0; --y) {
    for (int x = 0; x < kW; ++x) {
      const uint16_t v = fb[size_t(y) * kW + x];
      row[size_t(x) * 3] = uint8_t((v & 31) << 3);
      row[size_t(x) * 3 + 1] = uint8_t(((v >> 5) & 63) << 2);
      row[size_t(x) * 3 + 2] = uint8_t((v >> 11) << 3);
    }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  std::fclose(f);
  return true;
}

void blitCentered(Framebuffer& fb, const Image& img) {
  fb.clear();
  const int w = std::min(img.width, kW), h = std::min(img.height, kH);
  const int ox = (kW - w) / 2, oy = (kH - h) / 2;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      uint16_t v;
      if (img.bpp == 2) {
        v = img.pixels16[size_t(y) * img.width + x];
      } else {
        const uint8_t g = img.pixels8[size_t(y) * img.width + x];
        v = uint16_t((g >> 3) << 11 | (g >> 2) << 5 | (g >> 3));
      }
      fb.px[size_t(oy + y) * kW + ox + x] = v;
    }
  }
}

// SDL scan code -> DirectInput scan code (DIK_*, positional like the original key table DAT_005b50c8)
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

// joystick buttons 1..10 are queued like keys with the codes 0x64..0x6D (FUN_0048d960 / FUN_0048e350 ->
// KeyQueue_Push): here as key events with these otherwise unused scancodes
constexpr int kJoyScancode = 500;
bool isJoyScancode(SDL_Scancode sc) { return int(sc) >= kJoyScancode && int(sc) < kJoyScancode + 10; }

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

const std::map<std::string, FrontEnd::State>& stateNames() {
  static const std::map<std::string, FrontEnd::State> m = {
      {"intro", FrontEnd::State::Intro},       {"codename", FrontEnd::State::CodeName},
      {"mainmenu", FrontEnd::State::MainMenu}, {"credits", FrontEnd::State::Credits},
      {"titles", FrontEnd::State::Titles},     {"selectcity", FrontEnd::State::SelectCity},
      {"briefing", FrontEnd::State::Briefing}, {"world", FrontEnd::State::World},
      {"city", FrontEnd::State::City},         {"shop", FrontEnd::State::Department},
      {"drydock", FrontEnd::State::Department}, {"shipyard", FrontEnd::State::Department},
      {"agents", FrontEnd::State::Department}, {"refinery", FrontEnd::State::Refinery},
      {"refinery-raw", FrontEnd::State::Refinery}, {"refinery-factory", FrontEnd::State::Refinery},
      {"refinery-storage", FrontEnd::State::Refinery}, {"refinery-map", FrontEnd::State::Refinery},
      {"refinery-customer", FrontEnd::State::Refinery}, {"navigation", FrontEnd::State::Navigation},
      {"teleport", FrontEnd::State::Navigation},
      {"camera", FrontEnd::State::Navigation},
      {"dormant", FrontEnd::State::Navigation}, {"dormant-deep", FrontEnd::State::Navigation},
      {"options", FrontEnd::State::Options}, {"cargo", FrontEnd::State::Navigation},
      {"ownremote", FrontEnd::State::Navigation}, {"radio", FrontEnd::State::Navigation},
      {"radio-channels", FrontEnd::State::Navigation}, {"radio-people", FrontEnd::State::Navigation},
      {"radio-search", FrontEnd::State::Navigation}, {"radio-invite", FrontEnd::State::Navigation},
      {"radio-report", FrontEnd::State::Navigation}, {"radio-left", FrontEnd::State::Navigation},
      {"radio-wait", FrontEnd::State::Navigation}, {"trade", FrontEnd::State::Navigation},
      {"login", FrontEnd::State::NetEnter}, {"login-new", FrontEnd::State::NetEnter},
      {"login-wrong", FrontEnd::State::NetEnter}};
  return m;
}

// Maps window coordinates to the 640x480 logical framebuffer.
bool toLogical(SDL_Renderer* ren, float wx, float wy, int& lx, int& ly) {
  float x, y;
  if (!SDL_RenderCoordinatesFromWindow(ren, wx, wy, &x, &y)) return false;
  lx = int(x);
  ly = int(y);
  return true;
}
// *DAT_00642824 (valid flag of the price table): the outpost / refinery departments wait for it (A245);
// offline always set (FUN_004aeb00)
bool pricesReady() { return sarac::economy().valid; }

// --help: the options for players; the developer options (headless screenshots etc.) are listed in the source
std::string usageText() {
  return std::string("OpenSARAC ") + OPENSARAC_VERSION +
         " - a reimplementation of The SARAC Project (needs your own copy of the original game)\n"
         "\n"
         "usage: opensarac [options]\n"
         "\n"
         "  --data <dir>          the directory of the original game (with SARAC.EXE and DATA.ALL); otherwise\n"
         "                        OPENSARAC_DATA or \"GameDir = <dir>\" in the user configuration\n"
         "  --lang en|de|ja       the language edition of the game data; otherwise \"Language = ..\" in the user\n"
         "                        configuration, else detected from the files (the console and the window title\n"
         "                        show the edition in use)\n"
         "  --connect <host[:port]>  play online on an OpenSARAC server (default port " +
         std::to_string(sarac::net::kDefaultPort) + ")\n"
         "  --name <agent>        the agent name for online play\n"
         "                        both are stored in the user configuration (\"Server = ..\", \"Name = ..\") and used\n"
         "                        from there when they are not given\n"
         "  --offline             single player, even if the user configuration names a server\n"
         "  --password-file <f>   read the agent's password from the first line of this file instead of asking\n"
         "  --arena <n>           the arena of a combat server (default 1)\n"
         "  --viewer              browse the images of the game data\n"
         "  --midi-wav <in.mid> <out.wav> [seconds]  render a MIDI file with the built-in synthesizer\n"
         "  --version             print the version and the network protocol\n"
         "  --help                this text\n"
         "\n"
         "user configuration: " + install::userConfigFile().string() + "\n"
         "keys: as in the original (F1 in the game); change them in Options > Peripherals > Setup.\n";
}

}  // namespace

int main(int argc, char** argv) {
  std::string dataArg;  // --data (the game directory: install::locate)
  if (argc >= 4 && !std::strcmp(argv[1], "--midi-wav")) {  // listening test: <in.mid> <out.wav> [seconds] (A143 synth)
    std::ifstream f(argv[2], std::ios::binary);
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    MidiSong song;
    if (!parseMidi(data, song)) { std::fprintf(stderr, "not a MIDI file: %s\n", argv[2]); return 1; }
    const int rate = 44100, secs = argc > 4 ? std::atoi(argv[4]) : int(song.length) + 1;
    MidiSynth syn(rate);
    syn.load(std::move(song));
    std::vector<int16_t> pcm(size_t(rate) * 2 * size_t(secs));
    syn.render(pcm.data(), rate * secs);
    std::ofstream o(argv[3], std::ios::binary);
    auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = uint32_t(pcm.size() * 2);
    o.write("RIFF", 4); u32(36 + bytes); o.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(rate); u32(rate * 4);
    u16(4); u16(16); o.write("data", 4); u32(bytes);
    o.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(bytes));
    return o ? 0 : 1;
  }
  std::string shotPath, shotAsset, shotState, shotOkBox, shotQuestion, shotOkCancel, shotGfx;
  float pose[5] = {0, 0, 0, 0, 0};
  bool havePose = false;
  std::string shotView;
  std::string shotEffect;  // headless: "<bi path>,<ms>" spawns an effect 15 m ahead and advances it
  int shotDamage = 0;
  int shotMode = 0;
  std::string netAddr, netName;  // --connect / --name
  bool netOffline = false;       // --offline
  std::string netPasswordFile;   // --password-file (A303); not as an argument, others could see it in the process list
  int netArena = 1;  // --arena n (/Arena:n of Main_ParseCommandLine, 0 -> 1)
  int shotArmor = 0;   // --armor N: install N light armor plates (headless)
  float shotFire = -1;  // --fire T: fire the active weapon, then simulate T seconds (headless)
  int shotLaunchers = 0;  // --launcher N: install N light torpedo launchers in the weapon bays (headless)
  std::string shotLauncherKw = "LIGHT_TORPEDO_LAUNCHER";  // --launcher-type KEYWORD
  int shotHome = 0;    // --home 1..4: home city (SEL_CITY id) for headless runs    // --mode 1..5: cockpit (Socrates) mode for the screenshot  // --damage N: collision damage (zone 0) before the screenshot
  float simSeconds = 0;
  int mouseX = -1, mouseY = -1;
  std::string clicks;
  bool shotBeam = false;  // "x,y;x,y;..." applied in headless mode before rendering
  bool shotBoxes = false;      // headless: debug model boxes (Strg F12, debug flag on)
  bool shotNoCull = false;     // headless: draw both sides of every facet (comparison for A198)
  bool shotDockDevice = false;  // headless: docking device on, 3.2 s later
  int shotOrbit = -1;
  int shotSonarView = 0;
  bool shotSchool = false;  // headless: 15 m in front of the nearest school  // headless: Alt+S n times (2 = relief off: the SARAC's light cones are shown)
  float shotCapsule = -1;
  float shotDebris = -1;  // headless: release the capsule, then simulate n seconds (debris)
  bool viewer = false;
  std::string langArg;  // --lang: the edition of the game data (core/edition.h), else detected
  bool shotStats = false;
  int shotKeyHelp = 0;
  bool shotHelp = false;  // headless: F1 overview, page 1..3
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h") || !std::strcmp(argv[i], "-?")) {
      std::printf("%s", usageText().c_str());
      return 0;
    }
    if (!std::strcmp(argv[i], "--version")) {
      std::printf("OpenSARAC %s, protocol %u\n", OPENSARAC_VERSION, unsigned(sarac::net::kProtocolVersion));
      return 0;
    }
    if (!std::strcmp(argv[i], "--stats")) { shotStats = true; continue; }  // headless: Strg D line
    if (!std::strcmp(argv[i], "--f12")) { shotHelp = true; continue; }  // headless: F12 help of the shown screen
    if (!std::strcmp(argv[i], "--keyhelp") && i + 1 < argc) { shotKeyHelp = std::atoi(argv[++i]); continue; }  // F1 page
    if (!std::strcmp(argv[i], "--data") && i + 1 < argc) dataArg = argv[++i];
    else if (!std::strcmp(argv[i], "--shot") && i + 1 < argc) shotPath = argv[++i];
    else if (!std::strcmp(argv[i], "--asset") && i + 1 < argc) shotAsset = argv[++i];
    else if (!std::strcmp(argv[i], "--state") && i + 1 < argc) shotState = argv[++i];
    else if (!std::strcmp(argv[i], "--okbox") && i + 1 < argc) shotOkBox = argv[++i];  // headless: show an OK box
    else if (!std::strcmp(argv[i], "--gfx") && i + 1 < argc) shotGfx = argv[++i];  // headless: ground,objects,visual,size
    else if (!std::strcmp(argv[i], "--question") && i + 1 < argc) shotQuestion = argv[++i];  // headless: yes/no box
    else if (!std::strcmp(argv[i], "--okcancel") && i + 1 < argc) shotOkCancel = argv[++i];  // headless: OK/cancel
    else if (!std::strcmp(argv[i], "--lang") && i + 1 < argc) langArg = argv[++i];
    else if (!std::strcmp(argv[i], "--viewer")) viewer = true;
    else if (!std::strcmp(argv[i], "--connect") && i + 1 < argc) netAddr = argv[++i];
    else if (!std::strcmp(argv[i], "--offline")) netOffline = true;
    else if (!std::strcmp(argv[i], "--name") && i + 1 < argc) netName = argv[++i];
    else if (!std::strcmp(argv[i], "--password-file") && i + 1 < argc) netPasswordFile = argv[++i];
    else if (!std::strcmp(argv[i], "--arena") && i + 1 < argc) netArena = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--view") && i + 1 < argc) shotView = argv[++i];   // cockpit|external|forward|seraphim
    else if (!std::strcmp(argv[i], "--effect") && i + 1 < argc) shotEffect = argv[++i];
    else if (!std::strcmp(argv[i], "--clicks") && i + 1 < argc) clicks = argv[++i];
    else if (!std::strcmp(argv[i], "--beam")) shotBeam = true;
    else if (!std::strcmp(argv[i], "--dockdevice")) shotDockDevice = true;
    else if (!std::strcmp(argv[i], "--boxes")) shotBoxes = true;
    else if (!std::strcmp(argv[i], "--nocull")) shotNoCull = true;
    else if (!std::strcmp(argv[i], "--orbit") && i + 1 < argc) shotOrbit = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--sonarview") && i + 1 < argc) shotSonarView = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--school")) shotSchool = true;
    else if (!std::strcmp(argv[i], "--debris") && i + 1 < argc) shotDebris = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--capsule") && i + 1 < argc) shotCapsule = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--damage") && i + 1 < argc) shotDamage = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--mode") && i + 1 < argc) shotMode = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--home") && i + 1 < argc) shotHome = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--armor") && i + 1 < argc) shotArmor = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--launcher-type") && i + 1 < argc) shotLauncherKw = argv[++i];
    else if (!std::strcmp(argv[i], "--fire") && i + 1 < argc) shotFire = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--launcher") && i + 1 < argc) shotLaunchers = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--mouse") && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &mouseX, &mouseY);
    else if (!std::strcmp(argv[i], "--sim") && i + 1 < argc) simSeconds = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--pose") && i + 1 < argc)  // "cellX,cellZ,heightAboveGround,yawDeg,pitchDeg"
      havePose = std::sscanf(argv[++i], "%f,%f,%f,%f,%f", &pose[0], &pose[1], &pose[2], &pose[3], &pose[4]) == 5;
  }
  if (netOffline && !netAddr.empty()) {
    std::fprintf(stderr, "--offline and --connect exclude each other\n");
    return 2;
  }
  if (!netAddr.empty() && !sarac::net::parseAddress(netAddr)) {
    std::fprintf(stderr, "--connect: '%s' is not a server address (host or host:port)\n", netAddr.c_str());
    return 2;
  }
  if (!netName.empty() && !sarac::net::validPlayerName(netName)) {
    std::fprintf(stderr, "--name: '%s' is not a valid agent name\n", netName.c_str());
    return 2;
  }
  if (shotPath.empty() && !viewer) {  // pictures and the viewer depend on the command line only
    std::string cerr;
    const install::Online on = install::chooseOnline(netAddr, netName, netOffline, install::userConfigFile(), &cerr);
    if (!cerr.empty()) std::fprintf(stderr, "server not stored: %s\n", cerr.c_str());
    if (on.serverFromConfig && !sarac::net::parseAddress(on.server)) {
      const std::string msg = "\"Server = " + on.server + "\" in " + install::userConfigFile().string() +
                              " is not a server address (host or host:port).\n";
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenSARAC", msg.c_str(), nullptr);
      std::fprintf(stderr, "%s", msg.c_str());
      return 1;
    }
    netAddr = on.server;
    if (!on.server.empty()) {
      if (sarac::net::validPlayerName(on.name)) netName = on.name;
      std::printf("online: %s%s\n", on.server.c_str(),
                  on.serverFromConfig ? " (from the user configuration; --offline for single player)" : "");
    }
  }
  // the user's own installation of the original game (core/game_install.h)
  const install::Located where = install::locate(dataArg, argv[0]);
  const install::Check inst = install::check(where.dir);
  const fs::path dataDir = where.dir;
  std::string err;
  auto vfs = inst.ok ? Vfs::open(dataDir, &err) : nullptr;
  if (!vfs) {
    const std::string msg = install::howTo(where, inst) + (err.empty() ? "" : "(" + err + ")\n");
    if (shotPath.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenSARAC", msg.c_str(), nullptr);
    std::fprintf(stderr, "%s", msg.c_str());
    return 1;
  }
  for (const std::string& n : inst.notes) std::fprintf(stderr, "game data: %s\n", n.c_str());
  // the language edition of the data (core/edition.h): --lang, else "Language =" of the user configuration, else
  // detected from the files present; shown on the console and in the window title
  {
    std::string want = langArg;
    if (want.empty()) want = install::valueFromConfig(install::userConfigFile(), "Language").value_or("");
    const std::optional<Edition> wanted = want.empty() ? std::nullopt : parseEdition(want);
    if (!want.empty() && !wanted) {
      std::fprintf(stderr, "unknown language '%s' (use en, de or ja)\n", want.c_str());
      return 1;
    }
    const EditionChoice ed = chooseEdition(*vfs, wanted);
    if (ed.missing) {
      std::string msg = "The game data in " + dataDir.string() + " contain no " + editionName(ed.edition) +
                        " texts (" + editionFileName("TEXT\\TEXTS.TXT", ed.edition) + ").\n";
      if (!ed.present.empty()) {
        msg += "They contain:";
        for (Edition e : ed.present) msg += std::string(" ") + editionName(e) + " (--lang " + editionTextLanguage(e) +
                                            (e == Edition::Japanese ? "/ja" : "") + ")";
        msg += "\n";
      }
      if (shotPath.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenSARAC", msg.c_str(), nullptr);
      std::fprintf(stderr, "%s", msg.c_str());
      return 1;
    }
    vfs->setEdition(ed.edition);
    std::printf("game data: %s - %s%s%s\n", dataDir.string().c_str(), ed.describe().c_str(),
                inst.version.empty() ? "" : ", ", inst.version.c_str());
  }
  OwnTexts ownTexts;  // the own on-screen texts in the edition's language (config/lang/<en|de>.cfg)
  {
    std::string terr;
    if (!ownTexts.load(ownTextDir(argv[0]), editionTextLanguage(vfs->edition()), &terr))
      std::fprintf(stderr, "own texts: %s\n", terr.c_str());
  }

  std::vector<std::string> images;
  for (const auto& n : vfs->list()) {
    const auto u = Vfs::normalize(n);
    const auto ext = u.substr(u.rfind('.') + 1);
    if (ext == "CCC" || ext == "CLZ" || ext == "BLZ" || ext == "RLE") images.push_back(n);
  }
  size_t cur = 0;
  for (size_t i = 0; i < images.size(); ++i)
    if (Vfs::normalize(images[i]) == Vfs::normalize(shotAsset.empty() ? "DLG\\PODLO.CCC" : shotAsset)) cur = i;

  Framebuffer fb;
  FrontEnd front(*vfs);
  Ui hudUi(*vfs);
  RadioCursor radioCursor;  // DAT_00603b7c / DAT_00603b80: radio cursors, flipped per drawing (drawRadioDisplay)
  std::unique_ptr<World> world;
  CheatWords cheats;  // FUN_004730e0 (docs/gameplay/17_input.md)
  cheats.load(*vfs, front.catalog());
  Mixer* currentMixer = nullptr;
  std::string worldMsg;
  bool worldMsgQuestion = false;  // the window shows the private chat invitation (kind 4)
  // Strg D (FUN_00460a00 -> DAT_00643d24): FUN_00530810 line with the frame times of the last 16 frames
  // (DAT_005dbd58, 160000 / sum), simulation (DAT_00643d18) and draw time of the previous frame (DAT_00643d1c).
  // A173, sea frame FUN_00531580: DAT_00643d18 runs from the frame start over Movers_Tick FUN_00533d40, the
  // scene (Terrain_Render FUN_00544ca0) and the sound poll up to the line (FUN_00530810); DAT_00643d1c is the time of
  // the copy to the screen FUN_00530780 after the line and the HUD - shown in the next frame
  bool statsLine = shotStats;
  uint32_t frameTimes[16] = {};
  int frameTimeIdx = 0, simMs = 0, drawMs = 0;
  uint64_t simStart = 0;      // DAT_00643d18 at the frame start (0: no sea frame - screenshots)
  bool seaFramePresent = false;  // the sea frame ran: measure the copy to the screen (DAT_00643d1c)
  int slideNo = 0;  // DAT_00635194 (Strg Z, FUN_004609e0)
  std::vector<uint16_t> helpFrame;  // F12 over the world: the picture when the help opened
  KeyHelp keyHelp;  // F1 (FUN_00460640 / FUN_00462489): drawn once per page into keyHelpFb, the game stands meanwhile
  Framebuffer keyHelpFb;
  uint64_t worldMsgT = 0;
  uint64_t worldMsgMs = 3000;  // FUN_0043a880 parameter 2
  // FUN_0043a880: the same texts (and callback/kind) while the window is shown only extend the time (+0x42C);
  // otherwise the window is refilled and, unless parameter 9 is set, WARNING sounds (at sea, DAT_005dbd44 == 0)
  auto showMsg = [&](const std::string& m, uint64_t ms, bool silent) {
    const uint64_t now = SDL_GetTicks();
    const bool same = m == worldMsg && now - worldMsgT < worldMsgMs;
    if (!same && !silent && world) world->playMessageSound();
    worldMsg = m;
    worldMsgT = now;
    worldMsgMs = ms;
  };
  auto showWorldMsg = [&]() {
    if (std::string m = world->popMessage(); !m.empty()) showMsg(m, uint64_t(world->messageMs()), world->messageSilent());
  };
  // FUN_0054d670 draws the sonar labels (font 4 = SARAC8A, RESOURCE.RS$) into the sonar picture itself
  auto sonarTextRenderer = [&hudUi](std::vector<uint16_t>& buf, int w, int h, int x, int y, const std::string& t,
                                    uint16_t c, bool centred) {
    if (const Font* sf = hudUi.fontId(4)) sf->draw(buf.data(), w, h, centred ? x - sf->textWidth(t) / 2 : x, y, t, c);
  };
  auto ensureWorld = [&]() {
    if (!world) {
      world = std::make_unique<World>(*vfs);
      if (shotNoCull) world->debugSetBackfaceCulling(false);
      world->setSonarTextRenderer(sonarTextRenderer);
      if (currentMixer) world->setMixer(currentMixer);
      world->setCargo(&front.player.cargo);
      world->setPlayer(&front.player);
      if (front.mode == GameMode::Demo) front.player.debug = true;  // FUN_00474b00: DAT_0063971c == 4 -> +0x530 = 1
      world->setPlayerName(front.playerName);
      world->setShip(&front.player.ship);
      world->setRadioCityNames({front.cityNameBySel(1), front.cityNameBySel(2), front.cityNameBySel(3),
                                front.cityNameBySel(4), front.cityNameBySel(5)});  // city +0x120 (radio channel names)
      // chatchn.dat (FUN_0041c100): **assumption** A232 next to the agents directory, not in the game folder
      if (!front.saveDir.empty() && shotPath.empty()) {
        world->radioMut().setStore(front.saveDir.parent_path() / "chatchn.dat");
        world->radioMut().setPersonStore(front.saveDir.parent_path() / "chatmpl.dat");  // FUN_0041bf70 (A232)
      }
      world->setHomeCity(front.cityNameBySel(front.homeCity), front.homeCity);  // +0x3C1 (pirates 5 / 6 too)
      world->setShipClass(front.player.shipClass);
      world->onExpel = [&]() {  // FUN_004bfd10: home city lost (police boat of the home city destroyed)
        front.expel();
        world->setHomeCity(front.cityNameBySel(front.homeCity), front.homeCity);
        showMsg(front.lastMessage, 3000, false);  // FUN_0043a880: 3 s on screen
      };
    }
  };
  // refinery screen data (FUN_00517520 owner city, FUN_00517550): own -> player, city -> city name
  auto refineryInfo = [&](int r) {
    FrontEnd::RefineryInfo info;
    const Refinery& rf = world->refineries().refineries[size_t(r)];
    info.index = r;
    info.name = rf.name;
    info.level = rf.activeLevel(world->wallS());
    info.builtLevel = rf.level();
    info.own = rf.state == 1;
    for (const RefineryPlace& pl : rf.places)
      if (pl.torpedo) {
        info.towers.push_back(pl.level > 0 ? 1 : 0);
        info.towerDamage.push_back(pl.damage / 10000);
      }
      else if (pl.level > 0) {
        info.unitLevels.push_back(pl.level);
        info.unitDamage.push_back(pl.damage / 10000);
      }
    info.sellable = info.own && canSellToCity(rf, front.homeCity, world->wallS());
    info.cityPrice = cityPrice(rf, front.catalog());
    info.x = float(rf.x);
    info.z = float(rf.z);
    info.playerX = world->subPos().x;
    info.playerZ = world->subPos().z;
    {
      static const int kWorldOf[4] = {3, 0, 1, 2};  // SEL_CITY 1..4 -> world city index
      for (int i = 0; i < 4 && kWorldOf[i] < world->cityCount(); ++i) {
        const City& c = world->city(kWorldOf[i]);
        info.cities[size_t(i)] = {world->cellToWorldX(float(c.cellX)), world->cellToWorldZ(float(c.cellZ))};  // +0/+4
        info.cityMap[size_t(i)] = {c.mapX, c.mapZ};
      }
    }
    info.owner = info.own ? front.playerName : (rf.state == 3 && rf.ownerCity >= 1 && rf.ownerCity <= 4 ? front.cityNameBySel(rf.ownerCity) : "");
    const int city = info.own ? front.homeCity : rf.ownerCity;
    info.city = city >= 1 && city <= 4 ? front.cityNameBySel(city) : "";
    return info;
  };
  front.refineryInfoFor = [&](int r) { return refineryInfo(r); };

  front.repairTowerInWorld = [&](int r, int t) { if (world) world->repairTower(r, t); };
  front.playerAtWar = [&](int c) { return world && world->atWar(world->homeSelId(), c); };
  front.repairUnitInWorld = [&](int r, int l) { if (world) world->repairUnit(r, l); };
  front.sellRefineryInWorld = [&](int r) { if (world) world->sellRefineryToCity(r, front.homeCity); };
  front.renderModel = [&](const std::string& m, double ms, int w, int h, std::vector<uint16_t>& px) {
    ensureWorld();
    world->renderModelPreview(m, ms, w, h, px);
  };
  front.navMarkers = [&](uint16_t* nfb, int ox, int oy, int mode, int sel, bool navSet, float nx, float nz) {
    if (world) world->drawNavMap(nfb, ox, oy, mode, sel, navSet, nx, nz);
  };
  front.preloadWorld = [&]() { ensureWorld(); };  // loading screen FUN_00474b00 -> FUN_00530f60
  front.renderCity = [&](int c, std::vector<uint16_t>& cfb, std::vector<uint8_t>& ids) {
    ensureWorld();
    world->renderCityView(c, cfb, ids);
  };
  auto drawWorld = [&]() {
    if (!world) {
      world = std::make_unique<World>(*vfs);
      if (shotNoCull) world->debugSetBackfaceCulling(false);
      world->setSonarTextRenderer(sonarTextRenderer);
      world->setCargo(&front.player.cargo);
      world->setPlayer(&front.player);
      if (front.mode == GameMode::Demo) front.player.debug = true;  // FUN_00474b00: DAT_0063971c == 4 -> +0x530 = 1
      world->setPlayerName(front.playerName);
      world->setShip(&front.player.ship);
      world->setRadioCityNames({front.cityNameBySel(1), front.cityNameBySel(2), front.cityNameBySel(3),
                                front.cityNameBySel(4), front.cityNameBySel(5)});  // city +0x120 (radio channel names)
      // chatchn.dat (FUN_0041c100): **assumption** A232 next to the agents directory, not in the game folder
      if (!front.saveDir.empty() && shotPath.empty()) {
        world->radioMut().setStore(front.saveDir.parent_path() / "chatchn.dat");
        world->radioMut().setPersonStore(front.saveDir.parent_path() / "chatmpl.dat");  // FUN_0041bf70 (A232)
      }
      world->setHomeCity(front.cityNameBySel(front.homeCity), front.homeCity);  // +0x3C1 (names from the city files)
      if (shotPath.empty()) world->setMixer(currentMixer);
      if (havePose) world->setPose(pose[0], pose[1], pose[2], pose[3], pose[4]);
      if (shotView == "external") world->setView(World::View::External);
      else if (shotView == "forward") world->setView(World::View::Forward);
      else if (shotView == "seraphim") world->setView(World::View::Seraphim);
      else if (shotView == "port") world->setView(World::View::Port);
      else if (shotView == "aft") world->setView(World::View::Aft);
      else if (shotView == "starboard") world->setView(World::View::Starboard);
      else if (shotView == "up") world->setView(World::View::Up);
      else if (shotView == "down") world->setView(World::View::Down);
      if (shotBeam) world->toggleBeam();
      for (int k = 0; k < shotSonarView; ++k) world->cycleSonarView();
      if (shotSchool) std::printf("school: %d members\n", world->debugFaceSchool());
      if (shotBoxes) {
        front.player.debug = true;
        world->debugToggleBoxes();
      }
      if (shotDockDevice) {
        for (float t = 0; t < 2.1f; t += 0.02f) world->update(0.02f);  // switching on needs 2000 ms (FUN_004bef40)
        world->toggleDockingDevice();
        for (float t = 0; t < 3.2f; t += 0.02f) world->update(0.02f);
      }
      if (shotCapsule >= 0) {
        world->releaseCapsule();
        for (float t = 0; t < shotCapsule; t += 0.02f) world->update(0.02f);
      }
      if (shotDebris >= 0) {  // headless: police boat debris 40 m ahead, n ms later
        world->debugDebris("object\\maat\\police\\maat.ob", 4000);
        for (float t = 0; t < shotDebris / 1000.0f; t += 0.02f) world->update(0.02f);
      }
      if (shotOrbit >= 0) {  // headless: hold orbit key n (0..5 = keys 1..6) for 1 s (F4 camera)
        world->setOrbitKey(shotOrbit, true);
        for (float t = 0; t < 1.0f; t += 0.02f) world->update(0.02f);
        world->setOrbitKey(shotOrbit, false);
      }
      if (!shotEffect.empty()) {
        const size_t comma = shotEffect.find(',');
        const float ms = comma == std::string::npos ? 0 : float(std::atof(shotEffect.c_str() + comma + 1));
        const Vec3 p = world->subPos() + Vec3{std::sin(world->subYaw()) * 1500.0f, 0, std::cos(world->subYaw()) * 1500.0f};
        world->spawnEffect(shotEffect.substr(0, comma), p);
        for (float t = 0; t < ms / 1000.0f; t += 0.02f) world->update(0.02f);
      }
      if (shotMode > 0) world->setCockpitMode(shotMode);
      if (shotFire >= 0) {
        world->update(0.05f);
        world->fireKey();
        for (float t = 0; t < shotFire; t += 0.02f) world->update(0.02f);
      }
      if (simSeconds > 0) {  // headless test drive: full throttle for simSeconds
        world->subAction(SubAction::ThrottleUp, true);
        for (float t = 0; t < simSeconds; t += 1.0f / 30) world->update(1.0f / 30);
        world->subAction(SubAction::ThrottleUp, false);
      }
      else if (front.homeCity >= 1 && !havePose) world->placeAtCity(front.homeCity == 1 ? 3 : front.homeCity == 2 ? 0
                                                       : front.homeCity == 3 ? 1 : 2);
    }
    if (!shotGfx.empty()) {
      int g = 1, o = 1, v = 1, z = 5;
      std::sscanf(shotGfx.c_str(), "%d,%d,%d,%d", &g, &o, &v, &z);
      front.graphics.ground = g; front.graphics.objects = o; front.graphics.visual = v; front.graphics.size = z;
    }
    world->setGraphics({front.graphics.ground, front.graphics.objects, front.graphics.visual,
                        front.graphics.resolution == 1 ? front.graphics.size : 5, front.graphics.explosions,
                        front.graphics.lights, front.graphics.resolution});
    world->draw(fb.data());
    // FUN_005327d0 -> FUN_0043f510 every frame, in every view (also F11 and the remote camera)
    const bool origHud = world->ok();
    if (origHud) {  // CABIN\ONSCREEN.GX$ (FUN_0043eb90 / FUN_0043f510), docs/gameplay/16_cockpit_hud_sonar.md
      static std::vector<HudElement> hud = loadOnScreen(*vfs);
      const std::time_t now = std::time(nullptr);
      const std::tm* lt = std::localtime(&now);
      world->fillOnScreen(hud, lt ? lt->tm_hour : 0, lt ? lt->tm_min : 0, lt ? lt->tm_sec : 0);
      const bool blinkPhase = SDL_GetTicks() % 1000 < 500;  // FUN_0043be60: second colour for 500 ms each second
      if (const Font* hf = hudUi.font(9)) {               // font 2 = FONTS\FNT_XX09.FNP (RESOURCE.RS$)
        // FUN_0043f4d0: laid out in the 3D window; window y > 40 -> font 3 (FNT_XX08.FNP)
        int vx, vy, vw, vh;
        World::viewRect(world->graphics().screenSize, vx, vy, vw, vh);
        const Font* f3 = hudUi.fontId(3);
        const Font& use = vy > 40 && f3 ? *f3 : *hf;
        for (const HudElement& e : layoutOnScreen(hud, use, *hf, vx, vy, vw, vh))
          if (e.visible) drawHudElement(fb, hudUi, use, e, blinkPhase);
      }
    }
    if (statsLine)  // FUN_00530810 after the HUD (FUN_005327d0): font 1, white, at (0, 1) of the screen buffer
      if (const Font* sf = hudUi.fontId(1)) {
        uint32_t sum = 0;
        for (uint32_t t : frameTimes) sum += t;
        sum = std::max<uint32_t>(1, sum);
        char line[160];
        if (simStart) simMs = int(SDL_GetTicks() - simStart);  // DAT_00643d18 = now - frame start (A173)
        if (world->view() == World::View::Cockpit) {  // cockpit shown (DAT_00602dc8): only the rate, "%3i"
          std::snprintf(line, sizeof line, "%3i", int(160000 / sum));
        } else {
          static const std::string fmt = [&] {  // "%3i %2id %2io %4ih %4id  (%5i, %5i)  v=%2i%s %s:%d%% %d"
            std::string r;
            char c;
            for (uint32_t va = 0x5dbd9c; r.size() < 80 && vfs->readExe(va, &c, 1) && c; ++va) r += c;
            return r;
          }();
          const Vec3 p = world->subPos();
          // +0x218 / 100 height above ground, +0x214 / 100 depth (metres, DAT_0060f2dd = 0), x / z / 100, +0x154 * 36 /
          // 1000 km/h, texts 50 / 51, 100 - hull damage (FUN_004bfa90), DAT_00643c80 (never set: 0)
          std::snprintf(line, sizeof line, fmt.c_str(), int(160000 / sum), simMs, drawMs, world->heightAboveGround() / 100,
                        world->depth() / 100, int(p.x) / 100, int(p.z) / 100, world->sub().speedInt() * 36 / 1000,
                        front.catalog().text(50).c_str(), front.catalog().text(51).c_str(), world->lifePercent(), 0);
        }
        hudUi.drawText(fb, *sf, 0, 1, line, 0xFFFF);
      }
    if (const Font* f = hudUi.font(13)) {
      const int hy = world->view() == World::View::Cockpit ? 22 : 6;
      if (!origHud) hudUi.drawText(fb, *f, 8, hy, world->error(), 0x07FF);  // the world did not load
      if (world->beamOn()) hudUi.drawText(fb, *f, 8, hy + 16, world->beamInfo(ownTexts), 0xFFE0);
      const bool msgOn = !worldMsg.empty() && SDL_GetTicks() - worldMsgT < worldMsgMs;
      const Font* mf = hudUi.font(8);  // font 4 = SARAC8A (FUN_0043ac60 -> FUN_00488fa0(4))
      if (msgOn && mf) {
        // FUN_0043acb0 (cockpit: centred in the Socrates display CABIN\BDISPLAY.TX$ 176 326 292 x 140) / FUN_0043aec0
        // (no cockpit visible, from FUN_00531580: centred on the whole screen): lines wrapped to width - 15
        // (FUN_00503510), fill (8,8,8) at (x0-10, y0-10) (maxW+20) x (h+20), frame (200,0,0) 5 px around, text
        // (200,0,0) centred line by line, step 2 x line height
        const bool inCockpit = world->view() == World::View::Cockpit;
        const int DX = inCockpit ? 176 : 0, DY = inCockpit ? 326 : 0, DW = inCockpit ? 292 : 640, DH = inCockpit ? 140 : 480;
        std::vector<std::string> lines;
        {
          std::string cur, word;
          auto flushWord = [&] {
            if (word.empty()) return;
            const std::string tryLine = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && mf->textWidth(tryLine) > DW - 15) { lines.push_back(cur); cur = word; }
            else cur = tryLine;
            word.clear();
          };
          for (char ch : worldMsg) {
            if (ch == ' ') flushWord();
            else if (ch == '\n') { flushWord(); if (!cur.empty()) lines.push_back(cur); cur.clear(); }
            else word += ch;
          }
          flushWord();
          if (!cur.empty()) lines.push_back(cur);
          if (lines.size() > 8) lines.resize(8);
        }
        const int lh = mf->height;
        int maxW = 0;
        for (const std::string& l : lines) maxW = std::max(maxW, mf->textWidth(l));
        const int h = lh * int(lines.size()) * 2 - lh;
        const int x0 = (DW - maxW) / 2, y0 = (DH - h) / 2;
        const uint16_t red = uint16_t((200 & 0xF8) << 8), fill = uint16_t(((8 & 0xF8) << 8) | ((8 & 0xFC) << 3) | (8 >> 3));
        for (int yy = y0 - 10; yy < y0 - 10 + h + 20; ++yy)
          for (int xx = x0 - 10; xx < x0 - 10 + maxW + 20; ++xx) fb.set(DX + xx, DY + yy, fill);
        for (int xx = x0 - 5; xx <= x0 + maxW + 5; ++xx) { fb.set(DX + xx, DY + y0 - 5, red); fb.set(DX + xx, DY + y0 + h + 5, red); }
        for (int yy = y0 - 5; yy <= y0 + h + 5; ++yy) { fb.set(DX + x0 - 5, DY + yy, red); fb.set(DX + x0 + maxW + 5, DY + yy, red); }
        int ty = y0;
        for (const std::string& l : lines) {
          hudUi.drawText(fb, *mf, DX + (DW - mf->textWidth(l)) / 2, DY + ty, l, red);
          ty += 2 * lh;
        }
      } else if (msgOn) {  // no font 4: plain line
        std::string one = worldMsg;
        std::replace(one.begin(), one.end(), '\n', ' ');
        hudUi.drawText(fb, *f, 8, hy + 32, one, 0xFFFF);
      }
      if (const std::string dh = world->dockHint(ownTexts); !dh.empty()) hudUi.drawText(fb, *f, 8, hy + 48, dh, 0x07E0);
      if (world->view() == World::View::Cockpit && world->cockpitMode() == 1)
        if (const Font* sf = hudUi.font(8)) {  // status text part FUN_004434f0 (font 4 = SARAC8A), docs/gameplay/07_weapons.md
          // 640x480 (DAT_0063972a <= 0x28): D = 12, S = 6; icon box +0x3C x +0x40 = 21 x 60 (FUN_00442ec0).
          // Frame top T = F + 3 + D, bottom B = T + F + 60 + 8 (F = font height); slot k: x0 = 11 + k*(S + 21),
          // x1 = x0 + 23; icon scaled (FUN_00576e8a, 0 transparent) to 21x60 at (x0 + 1, T + 1); ammo "%d" (vtable
          // +0x270) centred at y = T + 65; number box (0,100,0) rows B+3..B+F+5 with "%d" (8,8,8) at y = B + 5;
          // colour (0,200,0) for the active slot, else (0,50,0). Active weapon name at (11, D), centred in
          // L = 4*(S + 21) + 10; too wide -> without "Ausgebaut " (338), still too wide -> scaled to width L.
          auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
          const int OX = 176, OY = 326, D = 12, S = 6, IW = 21, IH = 60, F = sf->height;
          const int T = F + 3 + D, B = T + F + IH + 8, step = S + IW, L = 4 * step + 10;
          auto put = [&](int x, int y, uint16_t c) {
            if (x >= 0 && y >= 0 && x < 292 && y < 140) fb.px[size_t(OY + y) * 640 + size_t(OX + x)] = c;
          };
          auto blitScaled = [&](const uint16_t* src, int sw, int sh, int pitch, int x, int y, int dw, int dh) {
            std::vector<int> col(size_t(std::max(1, dw)), 0);  // FUN_00576e8a: DDA column / row steps
            for (int i = 1, e = -2 * dw + 1, sx = 0; i < dw; ++i) {
              for (e += 2 * sw; e >= 0; e -= 2 * dw) ++sx;
              col[size_t(i)] = sx;
            }
            for (int j = 0, e = -2 * dh + 1, sy = 0; j < dh; ++j) {
              for (int i = 0; i < dw; ++i)
                if (col[size_t(i)] < sw && sy < sh)
                  if (const uint16_t v = src[size_t(sy) * pitch + size_t(col[size_t(i)])]) put(x + i, y + j, v);
              for (e += 2 * sh; e >= 0; e -= 2 * dh) ++sy;
            }
          };
          for (const World::WeaponLine& l : world->weaponLines()) {
            const int k = l.slot - 1, x0 = 11 + k * step, x1 = x0 + IW + 2;
            const uint16_t col = l.active ? rgb(0, 200, 0) : rgb(0, 50, 0);
            const bool shown = !l.blinkOff && !l.icon.empty();
            if (shown && l.active) {
              std::string nm = l.name;
              const std::string pre = front.catalog().text(338) + " ";
              if (sf->textWidth(nm) > L && nm.rfind(pre, 0) == 0) nm = nm.substr(pre.size());
              const int tw = sf->textWidth(nm);
              if (tw <= L) {
                hudUi.drawText(fb, *sf, OX + 11 + (L - tw) / 2, OY + D, nm, col);
              } else {  // FUN_00494160 temporary picture, scaled to L x F*L/tw
                Framebuffer tmp;
                hudUi.drawText(tmp, *sf, 0, 0, nm, col);
                blitScaled(tmp.px.data(), tw, F, 640, 11, D, L, F * L / tw);
              }
            }
            if (shown)
              if (const Image* ic = hudUi.image(l.icon); ic && !ic->pixels16.empty()) {
                blitScaled(ic->pixels16.data(), ic->width, ic->height, ic->width, x0 + 1, T + 1, IW, IH);
                const std::string a = std::to_string(l.ammo);
                hudUi.drawText(fb, *sf, OX + x0 + 1 + (IW + 2 - sf->textWidth(a)) / 2, OY + T + IH + 5, a, col);
              }
            for (int y = T; y <= B; ++y) { put(x0, y, col); put(x1, y, col); }
            for (int x = x0; x <= x1; ++x) { put(x, T, col); put(x, B, col); }
            for (int y = B + 3; y <= B + F + 5; ++y)
              for (int x = x0; x <= x1; ++x) put(x, y, rgb(0, 100, 0));
            const std::string n = std::to_string(l.slot);
            hudUi.drawText(fb, *sf, OX + x0 + (IW + 2 - sf->textWidth(n)) / 2, OY + B + 5, n, rgb(8, 8, 8));
          }
        }
      if (world->view() == World::View::Cockpit && world->cockpitMode() == 4)
        if (const Font* sf = hudUi.fontId(4)) {  // Socrates "Info" (FUN_004407c0 layout, docs/gameplay/16_cockpit_hud_sonar.md)
          // n lines, step = h / (n + 1), line i at y = step * (i + 1) (top), centred horizontally; a line wider than
          // the display is cut until width + 5 <= w. Font 4 = SARAC8A (FUN_00441cb0; font 3 only for Japanese),
          // colour (0,200,0) (asm 0x4407c9), alien line font 5 = ALIENFT (DAT_005a590c, 0x441ba7)
          const int alien = world->infoAlienLine();
          const Font* af = hudUi.fontId(5);
          const std::vector<std::string> lines = world->infoLines();
          const int n = std::min<int>(5, int(lines.size()));
          const int step = 140 / (n + 1);
          for (int idx = 0; idx < n; ++idx) {
            const Font* lf = idx == alien && af ? af : sf;
            std::string l = lines[size_t(idx)];
            if (lf->textWidth(l) > 292)
              while (!l.empty() && lf->textWidth(l) + 5 > 292) l.pop_back();
            hudUi.drawText(fb, *lf, 176 + (292 - lf->textWidth(l)) / 2, 326 + step * (idx + 1), l, 0x0640);
          }
        }
      if (world->view() == World::View::Cockpit && world->cockpitMode() == 5)
        if (const Font* sf = hudUi.fontId(4))  // Socrates "Ernte" in the big display (176,326 292x140), FUN_004426e0
          drawHarvestDisplay(fb, hudUi, *sf, *world, 176, 326, 292, 140);
      if (world->view() == World::View::Cockpit && world->cockpitMode() == 3)
        if (const Font* sf = hudUi.fontId(4))  // Socrates "Funk" FUN_00440710 (font 4; cursors flip per drawing)
          drawRadioDisplay(fb, hudUi, *sf, *world, 176, 326, 292, 140, radioCursor);
      if (world->view() == World::View::Cockpit && world->cockpitMode() == 6)
        if (const Font* sf = hudUi.fontId(4)) {  // team combat scores FUN_00442b00 (font 4, docs/gameplay/16_cockpit_hud_sonar.md)
          // w = width of "8"; columns at x = W - 21w / 15w / 9w; rows step H/8: header y = H/8 - 5 ("Feind" 157,
          // "Besiegt" 323, "Abstürze" 326) and below it 325 "besiegt" / 324 "worden"; then "Du" and the four teams
          // from y = 3H/8 with the name at x = 10; header and other teams (0,200,0), own row and team (200,0,0)
          auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
          const int OX = 176, OY = 326, W = 292, H = 140, w = sf->textWidth("8"), step = H / 8;
          const int c1 = W - 21 * w, c2 = W - 15 * w, c3 = W - 9 * w;
          const uint16_t green = rgb(0, 200, 0), red = rgb(200, 0, 0);
          int y = step - 5;
          hudUi.drawText(fb, *sf, OX + c1, OY + y, front.catalog().text(157), green);
          hudUi.drawText(fb, *sf, OX + c2, OY + y, front.catalog().text(323), green);
          hudUi.drawText(fb, *sf, OX + c3, OY + y, front.catalog().text(326), green);
          y += step;
          hudUi.drawText(fb, *sf, OX + c1, OY + y, front.catalog().text(325), green);
          hudUi.drawText(fb, *sf, OX + c2, OY + y, front.catalog().text(324), green);
          y += step + 5;
          for (const World::ScoreRow& r : world->scoreRows()) {
            const uint16_t col = r.own ? red : green;
            hudUi.drawText(fb, *sf, OX + 10, OY + y, r.name, col);
            hudUi.drawText(fb, *sf, OX + c1, OY + y, std::to_string(r.kills), col);
            hudUi.drawText(fb, *sf, OX + c2, OY + y, std::to_string(r.downed), col);
            hudUi.drawText(fb, *sf, OX + c3, OY + y, std::to_string(r.crashes), col);
            y += step;
          }
        }
      hudUi.drawText(fb, *f, 8, 462, ownTexts.get(world->view() == World::View::Seraphim ? "help.seraphim" : "help.drive"), 0x07FF);  // own key line (A301)
    }
  };

  // A303 (own): password prompt or the reason of a refused login on NET_ENT.DLG
  auto drawLogin = [&] {
    if (front.state() != FrontEnd::State::NetEnter) return;
    const FrontEnd::PasswordPrompt& p = front.passwordPrompt();
    const Font* f = hudUi.font(13);
    if (!f || (!p.active && front.loginNote().empty())) return;
    std::vector<std::pair<std::string, uint16_t>> lines;
    if (p.active) {
      lines.push_back({ownTexts.get(!p.newAccount ? "login.ask" : p.repeat ? "login.repeat" : "login.new",
                                    {front.playerName}), uint16_t(0xFFFF)});
      lines.push_back({std::string(std::min<size_t>(p.chars, 40), '*') + "_", uint16_t(0xFFE0)});
      lines.push_back({ownTexts.get(p.note.empty() ? "login.keys" : p.note), uint16_t(p.note.empty() ? 0x07FF : 0xFBE0)});
    } else {
      lines.push_back({ownTexts.get(front.loginNote()), uint16_t(0xFBE0)});
    }
    const int step = 20, h = step * int(lines.size()) + 12, y0 = 360;
    for (int y = y0; y < y0 + h; ++y)
      for (int x = 60; x < 580; ++x)
        fb.px[size_t(y) * 640 + size_t(x)] = y == y0 || y == y0 + h - 1 || x == 60 || x == 579 ? 0x07FF : 0x0000;
    for (size_t i = 0; i < lines.size(); ++i)
      hudUi.drawText(fb, *f, 320 - f->textWidth(lines[i].first) / 2, y0 + 8 + step * int(i), lines[i].first, lines[i].second);
  };

  // ---- headless screenshot ----
  if (!shotPath.empty()) {
    if (!shotAsset.empty()) {
      auto d = vfs->read(images[cur]);
      auto img = d ? decodeImage(images[cur], *d) : std::nullopt;
      if (!img) return 1;
      blitCentered(fb, *img);
    } else {
      auto it = stateNames().find(shotState.empty() ? "intro" : shotState);
      if (it == stateNames().end()) {
        std::fprintf(stderr, "unknown state %s\n", shotState.c_str());
        return 2;
      }
      if (shotHome > 0) front.homeCity = shotHome;
      auto prepareShip = [&] {
        for (int k = 0; k < shotArmor; ++k)
          for (const auto& it : front.catalog().items)
            if (it.keyword == "LIGHT_ARMOR")
              if (const int s = front.player.ship.freeArmorSlot(); s >= 0)
                front.player.ship.installArmor(s, ShipSystems::armorFromItem(it));
        if (shotDamage > 0) front.player.ship.takeDamage(shotDamage, 0);  // spread over all zones
        for (int k = 0; k < shotLaunchers; ++k)
          for (const auto& it : front.catalog().items)
            if (it.keyword == shotLauncherKw) cargo::place(front.player, it);
      };
      if (it->second != FrontEnd::State::City && it->second != FrontEnd::State::Department) prepareShip();
      if (it->second == FrontEnd::State::City || it->second == FrontEnd::State::Department) {
        front.enterCity(0);  // Gabriel
        prepareShip();       // after entering: a new agent gets a fresh ship there
        if (it->second == FrontEnd::State::Department)
          front.openDepartment(shotState == "drydock" ? front.repairDialog()
                               : shotState == "shipyard" ? std::string("DLG\\BUYSELL\\SARAC.DLG")
                               : shotState == "agents" ? std::string("DLG\\CHAT\\CHAT_CIT.DLG") : front.shopDialog());
      } else if (it->second == FrontEnd::State::Refinery) {  // own refinery #1 (headless check of the screen)
        ensureWorld();
        Refinery& r0 = world->refineries().refineries[0];
        r0.state = shotState == "refinery-customer" ? 3 : 1;  // customer: owned by a city
        if (r0.state == 3 && (r0.ownerCity < 1 || r0.ownerCity > 4)) r0.ownerCity = 1;
        front.enterRefinery(refineryInfo(0));
        using RS = RefineryScreens::Screen;
        if (shotState == "refinery-raw") front.openRefineryScreen(RS::Raw);
        else if (shotState == "refinery-factory") front.openRefineryScreen(RS::Factory);
        else if (shotState == "refinery-storage") front.openRefineryScreen(RS::Storage);
        else if (shotState == "refinery-map") front.openRefineryScreen(RS::Map);
      } else if (shotState == "trade") {  // transf24.dlg with Bob: own launcher held, his armor offered, trade room
        ensureWorld();
        const sarac::Catalog& cat = front.catalog();
        const sarac::CatalogItem *lt = nullptr, *ar = nullptr;
        for (const auto& it : cat.items) {
          if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
          if (it.keyword == "LIGHT_ARMOR") ar = &it;
        }
        int a = -1;
        if (lt) sarac::cargo::place(front.player, *lt, -1, 0, &a);
        world->radioMut().setPersonInfo(3, "Bob", 2, 3);
        world->radioMut().enterTrade(1001);
        world->radioMut().addMessage(1001, Radio::Sender::Other, "Bob", "Brauchst du Panzerung?", 0, 3);
        world->radioMut().addMessage(1001, Radio::Sender::Other, "Du", "Gern, gegen einen Werfer.", 0);
        sarac::Trade& tr = world->trade();
        tr.open(3);
        if (ar) tr.receive(front.player, {sarac::Trade::OfferItem, 0, 0, sarac::inv::Item{0, ar->id, 0, -1, -1, 0, 0, 0}}, 0);
        FrontEnd::TradeLink l;
        l.trade = &tr;
        l.partnerName = "Bob";
        l.lines = [&] { return world->tradeLines(); };
        front.openTradeAtSea(l);
        if (a >= 0) {
          tr.offerItem(front.player, a);
          tr.takeOut();
        }
        front.tradeRefresh();
      } else if (shotState.rfind("radio", 0) == 0) {  // Strg+R at sea (FUN_004795e0, CHAT_SUB.DLG) with two messages
        ensureWorld();
        world->radioMut().addMessage(20, Radio::Sender::Other, "Bob", "Hallo zusammen, ist jemand bei Gabriel unterwegs und kann mir mit Sauerstoff aushelfen?", 0, 3);
        world->radioMut().addMessage(20, Radio::Sender::Other, "Cid", "Ja, ich komme.", 0, 4);
        world->radioMut().setPersonInfo(3, "Bob", 2, 3);
        world->radioMut().setPersonInfo(4, "Cid", 0, 1);
        world->radioMut().toggleFriend(4);
        world->radioMut().findOrAddPerson(9);
        world->radioMut().setPersonInfo(9, "Ada", 5, 6);
        world->radioMut().toggleBlocked(9);
        FrontEnd::RadioLink l;
        l.radio = &world->radioMut();
        l.ownCity = world->radio().ownCity();
        l.square = world->mapSquare(world->subPos().x, world->subPos().z);
        l.priv = &world->privateChat();
        l.ownStation = 1;
        l.invite = [&](int st) { world->privateChat().open(st, 0, false); };
        front.openRadioScreen(l);
        if (shotState == "radio-invite") {  // CHAT_PRV: Bob invites
          world->privateChat().receive(3, 3, 0, "Bob", 0, true, false, true, false);
          front.radioPrivatePoll();
        }
        if (shotState == "radio-left") {  // CHAT_EPC: Bob left the private chat (FUN_004797e0)
          world->radioMut().enterPrivate(1001);
          world->privateChat().receive(3, 5, 1001, "", 0, true, false, true, false);
          front.radioPrivatePoll();
        }
        if (shotState == "radio-wait") {  // CHAT_PRS: waiting for Bob (4 s left)
          world->privateChat().open(3, 0, false);
          world->privateChat().tick(5500);
          front.radioPrivatePoll();
        }
        if (shotState == "radio-people") {  // page "Teilnehmer" with the menu CHAT_PLM.DLG on Bob
          front.pressButton(39);
          for (int y = 175; y < 440; ++y)
            if (front.debugLineAt(32, 100, y) == 1) { front.doubleClick(100, y); break; }
        }
        if (shotState == "radio-report") {  // "Melde Spieler" on Bob (menu line 3), first row unmarked
          front.pressButton(39);
          for (int y = 175; y < 440; ++y)
            if (front.debugLineAt(32, 100, y) == 1) { front.doubleClick(100, y); break; }
          front.debugMenuChoice(3);
          front.text("Beleidigung");
          front.reportRowClick(0);
          front.reportRowClick(0);
        }
        if (shotState == "radio-search") {  // "Suche Agenten" offline: "Agent Zed nicht gefunden"
          front.pressButton(39);
          front.pressButton(60);
          front.text("Zed");
          front.pressButton(61);
        }
        if (shotState == "radio-channels") {  // page "Kanäle" with the menu CHAT_CHM.DLG on row 6 (channel 20)
          world->radioMut().setSlot(2, 77);
          world->radioMut().setCurrent(2);
          front.pressButton(44);
          front.pressButton(38);
          for (int y = 175; y < 440; ++y)
            if (front.debugLineAt(31, 100, y) == 5) { front.doubleClick(100, y); break; }
        }
      } else if (shotState == "cargo") {  // B at sea (FUN_004785b0)
        ensureWorld();
        front.openCargoAtSea();
      } else if (shotState == "ownremote") {  // O at sea (FUN_004776d0): refineries 0 and 1 owned
        ensureWorld();
        world->refineries().refineries[0].state = 1;
        world->refineries().refineries[1].state = 1;
        front.openRefineryRemote({0, 1});
      } else if (shotState.rfind("dormant", 0) == 0) {
        FrontEnd::NavInfo n;
        n.dormant = true;
        n.tooDeep = shotState == "dormant-deep";
        front.openNavigation(n);
      } else if (shotState == "teleport" || shotState == "camera") {
        FrontEnd::NavInfo n;
        n.teleport = shotState == "teleport";
        n.camera = shotState == "camera";
        n.newCamera = n.camera;
        n.cameras = {{"Riff", 0, 0, 0, 0, 0}, {"Raffinerie Nord", 400000, 0, -300000, 0, 0}};
        front.player.cameras = n.cameras;  // the map draws the player's camera list (DAT_00642a64)
        ensureWorld();
        front.openNavigation(n);
      } else {
        front.jumpTo(it->second);
      }
      front.update(0);
      if (!shotOkBox.empty()) front.showOkBox(shotOkBox);
      if (!shotQuestion.empty()) front.showQuestion(shotQuestion, [](bool) {});
      if (!shotOkCancel.empty()) front.showOkCancel(shotOkCancel, [](bool) {});
      for (size_t p = 0; p < clicks.size();) {
        int cx = 0, cy = 0;
        const bool dbl = clicks[p] == 'd';  // "d x,y" = double click
        if (std::sscanf(clicks.c_str() + p + (dbl ? 1 : 0), "%d,%d", &cx, &cy) == 2) {
          if (dbl) front.doubleClick(cx, cy);
          else front.click(cx, cy);
        }
        const size_t n = clicks.find(';', p);
        if (n == std::string::npos) break;
        p = n + 1;
      }
      if (mouseX >= 0) front.mouseMove(mouseX, mouseY);
      if (it->second == FrontEnd::State::World) {
        drawWorld();
      } else {
        if (world && front.seaWidgets()) front.setProxiLamp(world->warningLampOn());
        front.draw(fb);
        if (int sx, sy, sw, sh; world && front.seaWidgets() && front.sonarWidget(sx, sy, sw, sh))
          world->drawMiniSonarAt(fb.data(), sx, sy, sw, sh);
      }
    }
    if (front.state() == FrontEnd::State::NetEnter) {
      if (shotState == "login-wrong") {
        front.netProgress(FrontEnd::NetStep::LoginFailed);
        front.setLoginNote("login.wrong");
      } else {
        front.askPassword(shotState == "login-new");
        front.text("12345");
      }
      front.draw(fb);
      drawLogin();
    }
    if (shotHelp) {
      const std::vector<uint16_t> screen = fb.px;
      if (front.state() == FrontEnd::State::World && world) {
        std::printf("help topic: %s\n", world->helpTopic().c_str());
        if (front.openHelp(world->helpTopic(), screen)) front.drawSub(fb);
      } else {
        std::printf("help topic: %s\n", front.helpTopic().c_str());
        if (front.openHelp(front.helpTopic(), screen)) front.draw(fb);
      }
    }
    if (shotKeyHelp > 0) {
      keyHelp.draw(fb, hudUi, front.keymap, front.catalog(), 0);
      for (int p = 1; p < shotKeyHelp && keyHelp.hasNext(); ++p) keyHelp.draw(fb, hudUi, front.keymap, front.catalog(), 2);
    }
    return writeBmp(shotPath, fb.px) ? 0 : 1;
  }

  // ---- interactive ----
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC)) {
    std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  SDL_Window* win = nullptr;
  SDL_Renderer* ren = nullptr;
  const std::string windowTitle =
      std::string("OpenSARAC ") + OPENSARAC_VERSION + " - " + editionName(vfs->edition()) + " edition";
  if (!SDL_CreateWindowAndRenderer(windowTitle.c_str(), kW * 2, kH * 2, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                   &win, &ren)) {
    std::fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
    return 1;
  }
  SDL_SetRenderLogicalPresentation(ren, kW, kH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
  SDL_SetRenderVSync(ren, 1);
  SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, kW, kH);
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);

  // Audio: SDL3 stream pulls stereo s16 from the software mixer.
  Mixer mixer(*vfs, 44100);
  SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
  SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
      [](void* ud, SDL_AudioStream* st, int additional, int) {
        static std::vector<int16_t> buf;
        const int frames = additional / 4;
        if (frames <= 0) return;
        buf.resize(size_t(frames) * 2);
        static_cast<Mixer*>(ud)->mix(buf.data(), frames);
        SDL_PutAudioStreamData(st, buf.data(), frames * 4);
      },
      &mixer);
  if (audio) SDL_ResumeAudioStreamDevice(audio);
  else std::fprintf(stderr, "audio disabled: %s\n", SDL_GetError());
  front.setMixer(&mixer);
  currentMixer = &mixer;
  if (char* pref = SDL_GetPrefPath("OpenSARAC", "OpenSARAC")) {  // macOS: ~/Library/Application Support/OpenSARAC/OpenSARAC/
    front.saveDir = fs::path(pref) / "agents";
    SDL_free(pref);
  }
  Music music;
  front.onMusicVolume = [&](float v) { music.setVolume(v); };
  // joystick: the first device (FUN_0048e3b0 joyGetDevCapsA(0)); axes X, Y, Z (throttle), R (rudder) in the winmm
  // order and range 0..65535 (**assumption** A180: SDL axis 0..3 = X, Y, Z, R), POV = hat 0 in degrees
  SDL_Joystick* joystick = nullptr;
  SDL_Gamepad* gamepad = nullptr;  // a known gamepad: the XInput layout of joy::fromPad (A180)
  {
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) {
      if (n > 0) {
        if (SDL_IsGamepad(ids[0])) gamepad = SDL_OpenGamepad(ids[0]);
        joystick = gamepad ? SDL_GetGamepadJoystick(gamepad) : SDL_OpenJoystick(ids[0]);
      }
      SDL_free(ids);
    }
    if (joystick) {
      const int axes = gamepad ? 4 : SDL_GetNumJoystickAxes(joystick);
      front.joyCaps.present = true;
      front.joyCaps.throttle = axes >= 3;  // JOYCAPS_HASZ -> 0x100
      front.joyCaps.rudder = axes >= 4;    // JOYCAPS_HASR -> 0x80
    }
  }
  // force feedback (docs/gameplay/17_input.md): the 14 DirectInput effects of the table 0x5C3A18 (FUN_0044cf70 periodic,
  // 0x44c7c0.. custom forces) as SDL haptic effects - **approximation** A183: times us -> ms, levels 0..10000 ->
  // 0..32767, polar directions kept; A184: missing wave forms become a sine, custom forces (SDL: unsigned samples)
  // take the magnitudes with the direction turned by 180 degrees for negative samples, without custom support a
  // constant force of the largest sample. DAT_0063a7d8 (device ready) = at least one effect created.
  SDL_Haptic* haptic = joystick ? SDL_OpenHapticFromJoystick(joystick) : nullptr;
  SDL_HapticEffect ffEff[14];
  int ffIds[14];
  Uint16 ffData[14][5];
  uint32_t ffRunning = 0;  // DAT_0063a7dc: running continuous effects
  bool ffReady = false;
  std::fill(std::begin(ffIds), std::end(ffIds), -1);
  if (haptic) {
    const Uint32 feat = SDL_GetHapticFeatures(haptic);
    auto level = [](int v) { return int(int64_t(std::clamp(v, -10000, 10000)) * 32767 / 10000); };
    for (int i = 0; i < 14; ++i) {
      const joy::FfEffect& f = joy::ffEffects()[i];
      SDL_HapticEffect& e = ffEff[i];
      SDL_zero(e);
      SDL_HapticDirection dir;
      SDL_zero(dir);
      dir.type = SDL_HAPTIC_POLAR;
      dir.dir[0] = f.direction;
      const Uint32 len = f.durationUs < 0 ? SDL_HAPTIC_INFINITY : Uint32(f.durationUs / 1000);
      if (f.kind != joy::FfEffect::Custom) {
        Uint16 type = f.kind == joy::FfEffect::Sine ? SDL_HAPTIC_SINE
                      : f.kind == joy::FfEffect::Square ? SDL_HAPTIC_SQUARE : SDL_HAPTIC_SAWTOOTHUP;
        if (!(feat & type)) type = SDL_HAPTIC_SINE;
        if (!(feat & type)) continue;
        e.periodic.type = type;
        e.periodic.direction = dir;
        e.periodic.length = len;
        e.periodic.period = Uint16(f.periodUs / 1000);
        e.periodic.magnitude = Sint16(level(f.magnitude));
        e.periodic.offset = Sint16(level(f.offset));
        e.periodic.attack_length = Uint16(f.attackUs / 1000);
        e.periodic.attack_level = Uint16(level(f.attackLevel));
        e.periodic.fade_length = Uint16(f.fadeUs / 1000);
        e.periodic.fade_level = Uint16(level(f.fadeLevel));
      } else {
        int peak = 0;
        for (int k = 0; k < f.sampleCount; ++k)
          if (std::abs(f.samples[k]) > std::abs(peak)) peak = f.samples[k];
        if (peak < 0) dir.dir[0] = (f.direction + 18000) % 36000;
        if (feat & SDL_HAPTIC_CUSTOM) {
          for (int k = 0; k < f.sampleCount; ++k) ffData[i][k] = Uint16(std::abs(level(f.samples[k])));
          e.custom.type = SDL_HAPTIC_CUSTOM;
          e.custom.direction = dir;
          e.custom.length = len;
          e.custom.channels = 1;
          e.custom.period = Uint16(f.periodUs / 1000);
          e.custom.samples = Uint16(f.sampleCount);
          e.custom.data = ffData[i];
        } else if (feat & SDL_HAPTIC_CONSTANT) {
          e.constant.type = SDL_HAPTIC_CONSTANT;
          e.constant.direction = dir;
          e.constant.length = len;
          e.constant.level = Sint16(std::abs(level(peak)));
        } else {
          continue;
        }
      }
      ffIds[i] = SDL_CreateHapticEffect(haptic, &e);
      if (ffIds[i] >= 0) ffReady = true;
    }
  }
  // FUN_0048d4b0 with force feedback: auto-centre off (DIPROP_AUTOCENTER = 0) and the spring of FUN_0044cb00 on X
  // and Y (joy::kFfSpring); only if it is created is the device ready (else the effects are released, FUN_0048d700).
  // It runs while the option is on (the original rebuilds the device on a change, A184)
  int ffSpring = -1;
  if (haptic && ffReady) {
    ffReady = false;
    if (SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_SPRING) {
      SDL_HapticEffect sp;
      SDL_zero(sp);
      sp.condition.type = SDL_HAPTIC_SPRING;
      sp.condition.direction.type = SDL_HAPTIC_CARTESIAN;
      sp.condition.length = SDL_HAPTIC_INFINITY;
      for (int a = 0; a < 2; ++a) {  // DICONDITION: offset, +/- coefficient, +/- saturation, dead band
        const Uint16 sat = Uint16(int64_t(joy::kFfSpring.saturation) * 65535 / 10000);
        const Sint16 k = Sint16(int64_t(joy::kFfSpring.coefficient) * 32767 / 10000);
        sp.condition.right_sat[a] = sp.condition.left_sat[a] = sat;
        sp.condition.right_coeff[a] = sp.condition.left_coeff[a] = k;
        sp.condition.deadband[a] = Uint16(joy::kFfSpring.deadBand);
        sp.condition.center[a] = Sint16(joy::kFfSpring.offset);
      }
      ffSpring = SDL_CreateHapticEffect(haptic, &sp);
      ffReady = ffSpring >= 0;
    }
    if (!ffReady) {
      for (int& id : ffIds)
        if (id >= 0) { SDL_DestroyHapticEffect(haptic, id); id = -1; }
    }
  }
  bool springOn = false;
  auto setSpring = [&](bool on) {  // option on: auto-centre off and the spring; off: the device's auto-centre again
    if (ffSpring < 0 || on == springOn) return;
    springOn = on;
    if (SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_AUTOCENTER) SDL_SetHapticAutocenter(haptic, on ? 0 : 100);
    if (on) SDL_RunHapticEffect(haptic, ffSpring, SDL_HAPTIC_INFINITY);
    else SDL_StopHapticEffect(haptic, ffSpring);
  };
  // own addition (A184): pads without haptic but with rumble motors get the effects mixed into two motor levels
  const bool rumble = !ffReady && joystick &&
                      SDL_GetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, false);
  joy::Rumble rumbleMix;
  uint16_t rumbleLow = 0, rumbleHigh = 0;
  uint64_t rumbleAt = 0;
  if (rumble) ffReady = true;
  front.joyCaps.ff = ffReady;  // FUN_0048d490: 0x40 (force feedback)
  // FUN_0048df80 (ECX bit, EDX 1/2), FUN_0048e030 (direction first, FUN_0044cea0), FUN_0048e160 (mode 0: all off)
  auto runForceFeedback = [&](const std::vector<World::FfCmd>& cmds) {
    if (rumble) {  // FUN_0048df80 / FUN_0048e160 on the rumble mix
      const int64_t now = int64_t(SDL_GetTicks());
      for (const World::FfCmd& c : cmds) {
        if (c.mode == 0) rumbleMix.stopAll();
        else if (c.mode == 1) rumbleMix.start(c.bit, now);
        else if (c.mode == 2) rumbleMix.stop(c.bit);
      }
      ffRunning = 0;
      for (const joy::FfEffect* e = joy::ffEffects(); e != joy::ffEffects() + 14; ++e)
        if (e->continuous && rumbleMix.running(e->bit)) ffRunning |= e->bit;
      return;
    }
    for (const World::FfCmd& c : cmds) {
      if (c.mode == 0) {
        if (haptic) SDL_StopHapticEffects(haptic);
        ffRunning = 0;
        continue;
      }
      int i = 0;
      while (i < 14 && joy::ffEffects()[i].bit != c.bit) ++i;
      if (i == 14 || ffIds[i] < 0) continue;
      if (joy::ffEffects()[i].continuous) {
        if (c.mode == 1 && !(ffRunning & c.bit)) {
          SDL_RunHapticEffect(haptic, ffIds[i], 1);
          ffRunning |= c.bit;
        } else if (c.mode == 2 && (ffRunning & c.bit)) {
          SDL_StopHapticEffect(haptic, ffIds[i]);
          ffRunning &= ~c.bit;
        }
      } else if (c.mode == 1) {
        if (c.dir >= 0 && ffEff[i].type != SDL_HAPTIC_CUSTOM && ffEff[i].type != SDL_HAPTIC_CONSTANT) {
          ffEff[i].periodic.direction.dir[0] = c.dir;
          SDL_UpdateHapticEffect(haptic, ffIds[i], &ffEff[i]);
        }
        SDL_RunHapticEffect(haptic, ffIds[i], 1);
      }
    }
  };
  std::vector<uint16_t> teleOld, teleNew;  // DAT_00643d08 / DAT_00643d0c
  int teleFade = 0;                        // DAT_00643d10
  uint64_t teleFadeAt = 0;                 // DAT_00643d14 + 100
  joy::Raw joyRaw;
  auto pollJoystick = [&] {  // FUN_0048d7c0 / joyGetPosEx (FUN_0048e200)
    joy::Raw r;
    if (gamepad && SDL_GamepadConnected(gamepad)) {
      joy::Pad p;
      p.lx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX);
      p.ly = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY);
      p.rx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
      p.ry = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY);
      p.lt = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
      p.rt = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
      p.up = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
      p.down = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
      p.left = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
      p.right = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
      static constexpr SDL_GamepadButton kButtons[10] = {
          SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
          SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_BACK,
          SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
      for (int i = 0; i < 10; ++i) p.button[i] = SDL_GetGamepadButton(gamepad, kButtons[i]);
      r = joy::fromPad(p);
    } else if (joystick && SDL_JoystickConnected(joystick)) {
      r.ok = true;
      const int axes = SDL_GetNumJoystickAxes(joystick);
      auto ax = [&](int i) { return i < axes ? int(SDL_GetJoystickAxis(joystick, i)) + 32768 : 32767; };
      r.x = ax(0); r.y = ax(1); r.z = ax(2); r.r = ax(3);
      if (SDL_GetNumJoystickHats(joystick) > 0) {
        switch (SDL_GetJoystickHat(joystick, 0)) {
          case SDL_HAT_UP: r.pov = 0; break;
          case SDL_HAT_RIGHTUP: r.pov = 45; break;
          case SDL_HAT_RIGHT: r.pov = 90; break;
          case SDL_HAT_RIGHTDOWN: r.pov = 135; break;
          case SDL_HAT_DOWN: r.pov = 180; break;
          case SDL_HAT_LEFTDOWN: r.pov = 225; break;
          case SDL_HAT_LEFT: r.pov = 270; break;
          case SDL_HAT_LEFTUP: r.pov = 315; break;
          default: r.pov = -1; break;
        }
      }
      const int buttons = std::min(10, SDL_GetNumJoystickButtons(joystick));
      for (int i = 0; i < buttons; ++i)
        if (SDL_GetJoystickButton(joystick, i)) r.buttons |= 1u << i;
    }
    // FUN_0048e200: a POV change (DAT_005c3a0c) keeps the old buttons and marks a button change of the same poll
    // (DAT_0063a7c4 / a7c0); it stays ignored while the POV is held with these buttons (hats that also report buttons)
    static int povLast = -1;
    static bool pending = false;
    static uint32_t pendingButtons = 0;
    if (r.ok) {
      const uint32_t now = r.buttons;
      if (r.pov != povLast) {
        r.buttons = joyRaw.buttons;
        pending = now != joyRaw.buttons;
        pendingButtons = now;
        povLast = r.pov;
      } else if (pending && r.pov != -1 && pendingButtons == now) {
        r.buttons = joyRaw.buttons;
      } else {
        pending = false;
      }
    }
    // a changed button bit i -> key event 100 + i (press type 0 / release type 1, DAT_0063a7e8 = the old bits)
    for (int i = 0; i < 10; ++i)
      if (((r.buttons ^ joyRaw.buttons) >> i) & 1) {
        SDL_Event e{};
        e.type = (r.buttons >> i & 1) ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.timestamp = SDL_GetTicksNS();
        e.key.scancode = SDL_Scancode(kJoyScancode + i);
        e.key.key = SDLK_UNKNOWN;
        e.key.mod = SDL_GetModState();
        e.key.down = e.type == SDL_EVENT_KEY_DOWN;
        SDL_PushEvent(&e);
      }
    joyRaw = r;
  };
  front.loadOptions();  // <saveDir>/sarac.cfh (0x9B bytes of DAT_0060f288, FUN_00427390)
  auto musicFile = [&](const char* name) {  // loose files in the game directory (not in DATA.ALL)
    for (const auto& n : {std::string("SOUND/") + name, std::string("sound/") + name}) {
      std::error_code ec;
      if (fs::exists(vfs->gameDir() / n, ec)) return (vfs->gameDir() / n).string();
    }
    return std::string();
  };

  auto showAsset = [&](size_t i) {
    if (images.empty()) return;
    cur = i % images.size();
    auto d = vfs->read(images[cur]);
    auto img = d ? decodeImage(images[cur], *d) : std::nullopt;
    if (img) blitCentered(fb, *img);
    char title[256];
    std::snprintf(title, sizeof title, "OpenSARAC Viewer – [%zu/%zu] %s %dx%d", cur + 1, images.size(),
                  images[cur].c_str(), img ? img->width : 0, img ? img->height : 0);
    SDL_SetWindowTitle(win, title);
  };
  if (viewer) showAsset(cur);

  bool textInput = false;
  // WM_CHAR of the original (FUN_00464880, event type 2): the composed character (dead keys, input methods). On a
  // desktop SDL delivers it as SDL_EVENT_TEXT_INPUT only while text input is on, so it stays on all the time there; the
  // key events still arrive as before (A188). With an on-screen keyboard (it would pop up) the key code of the layout.
  const bool composedChars = !SDL_HasScreenKeyboardSupport();
  // Multiplayer: client session next to the single-player flow; only at sea the own submarine is reported
  // and the others are shown (docs/server.md)
  std::unique_ptr<sarac::net::Transport> netT;
  std::unique_ptr<sarac::net::Client> netC;
  // the radio screen's link (FUN_004795e0 -> Chat_Handler FUN_004e8ad0): Strg+R at sea and, online, the agents' room
  // of a city (A54)
  auto fillRadioLink = [&](FrontEnd::RadioLink& l) {
    l.radio = &world->radioMut();
    l.combat = world->combat();
    l.jammed = world->jammed();      // DAT_00603b64: own jammer or one of the others (FUN_0041f230)
    l.ownJammer = world->jamming();  // DAT_00603b60
    l.descrambler = world->descrambler();
    l.ownCity = world->radio().ownCity();  // team in team combat
    l.square = world->mapSquare(world->subPos().x, world->subPos().z);
    l.say = [&](const std::string& t) { world->radioSay(t); };
    const bool online = netC && netC->state() == sarac::net::Client::State::Online;
    if (online) {  // private chat (FUN_004e4b00)
      l.priv = &world->privateChat();
      l.ownStation = netC->welcome().station;
      l.invite = [&](int st) { world->privateChat().open(st, int64_t(SDL_GetTicks()), world->jammed()); };
      l.report = [&](const sarac::PlayerReport::Out& o) {  // 0x93 / 0x94 (FUN_0041f720)
        if (netC && netC->state() == sarac::net::Client::State::Online)
          netC->send(sarac::net::encode(sarac::net::ReportPlayer{uint16_t(o.station), o.about, o.subject, o.lines}),
                     sarac::net::Delivery::Reliable);
      };
      l.find = [&](const std::string& n) {  // DAT_005c6010: 0xB3 FUN_004ae0c0
        if (netC && netC->state() == sarac::net::Client::State::Online)
          netC->send(sarac::net::encode(sarac::net::ChatFind{n}), sarac::net::Delivery::Reliable);
      };
    }
  };
  // Agententreff in SEL_DEP: online the radio screen with CHAT_CIT / CHAT_PIR, offline (false) the AgentMeet
  front.cityRadio = [&](FrontEnd::RadioLink& l) {
    if (!world || !netC || netC->state() != sarac::net::Client::State::Online || world->combat()) return false;
    fillRadioLink(l);
    return true;
  };
  RemoteSubs remotes;
  bool netInit = false, netHasLast = false, netTransportsAsked = false;
  Vec3 netLastPos;
  bool netPlaced = false;  // put at a city gate since the last report: reported as a jump
  int64_t netLastMs = 0;
  auto netState = sarac::net::Client::State::Idle;
  if (!netAddr.empty() && !viewer) {  // the connection starts from the main menu (FrontEnd::State::NetEnter)
    front.netAddress = netAddr;
    front.arena = netArena >= 1 && netArena <= 10 ? netArena : 1;
    if (!netName.empty()) front.playerName = netName;
  }
  bool netEntered = false;  // FrontEnd::netOnline done for this session
  const World* netCountersWorld = nullptr;  // the world that got the record's counters
  // A266: leaving a city online waits for the SARACs at its gates (0x3D -> 0x3E / 0x3F, DAT_005c6014)
  struct CityLeave { bool waiting = false; int city = -1, sel = 0; uint64_t since = 0; std::vector<sarac::Vec3> saracs; };
  CityLeave cityLeave;
  bool exitGateChosen = false;  // the 0x3F answer picked the exit gate (FUN_004c0e10)
  uint64_t cityStaySince = 0;  // SDL ticks when the city was entered from the sea (transport ships fly on)
  // **assumption** A266: the original waits for 0x3F without a limit (Main FUN_00471f70); OpenSARAC gives up after
  // this long (the server may refuse a request) and then picks like offline: a random gate of all
  constexpr uint64_t kCityLeaveWaitMs = 3000;
  // the inventory is the server's - asked for once online, replaced by every CargoState of the server, own
  // changes reported (at most every 250 ms)
  bool netCargoReady = false;
  int netPricesCity = 0;        // SEL_CITY of the last price request (0x1E)
  int64_t netPricesAt = 0;      // its time (FUN_004426e0: again after 30000 ms)
  // A245: key O set mode 0x20000002; FUN_004776d0 opens the refinery hub only with a valid price table and
  // otherwise stays in the mode (returns 1) until *DAT_00642824 is set or the player is destroyed (+0x190 -> mode 1)
  bool refineryKeyWait = false;
  std::array<int, 6> netChatSlots{-1, -1, -1, -1, -1, -1};  // radio memories last sent (0x16; 4 private, 5 trade room)
  sarac::inv::Items netCargoLast;
  int netCreditsLast = 0, netClassLast = 0;
  std::pair<int, std::string> netCamName{-1, {}};  // camera name sent as refinery name (0x7C), until 0xA3
  sarac::inv::Ship netShipLast;  // the ship's parts last sent
  uint32_t netHitsApplied = 0, netHitsSent = 0;  // A281: last HitsTaken::seq applied / reported
  int64_t netCargoSentMs = 0;
  // game types of the server (sgames): 1 team combat, 2 free for all, 10 full game
  auto netGameCode = [](GameMode m) -> uint8_t {
    return m == GameMode::TeamCombat ? 1 : m == GameMode::FreeForAll ? 2 : m == GameMode::Demo ? 0 : 10;
  };
  std::vector<sarac::net::ScoreEvent> netScoreEvents;  // points events for the server (0x90)
  bool netWarsKnown = false;  // the first 0x26 belongs to the start information (DAT_006427f4 = 0)
  // A303: the password of the last login, kept in memory only (a new combat game asks no second time)
  std::string netPassword, netPasswordName;
  bool netPasswordFromFile = false;
  if (!netPasswordFile.empty()) {
    std::ifstream in(netPasswordFile);
    if (!std::getline(in, netPassword)) {
      std::fprintf(stderr, "--password-file: cannot read %s\n", netPasswordFile.c_str());
      return 2;
    }
    if (!netPassword.empty() && netPassword.back() == '\r') netPassword.pop_back();
    if (!sarac::net::auth::validPassword(netPassword)) {
      std::fprintf(stderr, "--password-file: the password needs at least %zu characters\n",
                   sarac::net::auth::kMinPasswordChars);
      return 2;
    }
    netPasswordFromFile = true;
  }
  auto netStart = [&]() {  // NET_ENT.DLG opened: (re)connect with the name and game of CODENAME
    using Step = FrontEnd::NetStep;
    if (netC) netC->leave();
    netC.reset();
    remotes.clear();
    netEntered = false;
    netHasLast = false;
    netCargoReady = false;
    netHitsApplied = netHitsSent = 0;
    netChatSlots = {-1, -1, -1, -1, -1, -1};
    sarac::economy().valid = false;  // FUN_004aeb00 online: no prices until the server's 0x1F
    sarac::resetMissions(false);     // online (DAT_005c6010 != 0): no start mission, the server's 0x72 fill the list
    netPricesCity = 0;
    refineryKeyWait = false;
    netScoreEvents.clear();
    netWarsKnown = false;
    netState = sarac::net::Client::State::Idle;
    std::string err;
    if (!netInit) {
      if (!sarac::net::initNetworking(&err)) { front.netProgress(Step::ConnectFailed, err); return; }
      netInit = true;
      netT = sarac::net::createTransport();
    }
    netC = std::make_unique<sarac::net::Client>(*netT);
    if (netPasswordFromFile || netPasswordName == front.playerName) netC->setPassword(netPassword);
    netC->createAccounts = netPasswordFromFile;
    if (!netC->start(front.netAddress, front.playerName, netGameCode(front.mode), &err,
                     uint8_t(std::clamp(front.arena, 1, 10)))) {
      netC.reset();
      front.netProgress(Step::ConnectFailed, err);
    }
  };
  auto netFrame = [&]() {
    using sarac::net::Client;
    const int64_t now = int64_t(SDL_GetTicks());
    netC->tick(now);
    if (auto pw = front.takePassword()) {  // A303
      if (netC->providePassword(*pw)) {
        netPassword = *pw;
        netPasswordName = front.playerName;
      }
      sarac::net::auth::wipe(*pw);
    }
    if (netC->state() == Client::State::NeedPassword && front.state() != FrontEnd::State::NetEnter) {  // Esc
      netC->leave();
      netC.reset();
      netState = Client::State::Idle;
      return;
    }
    if (netC->state() != netState) {
      using Step = FrontEnd::NetStep;
      const auto before = netState;
      netState = netC->state();
      // NET_ENT.DLG steps: connection (1 / 2), login (3 / 4)
      if (netState == Client::State::LoggingIn) front.netProgress(Step::ConnectOk);
      if (netState == Client::State::NeedPassword) {
        front.netProgress(Step::ConnectOk);
        front.askPassword(netC->newAccount());
      }
      if (netState == Client::State::Online) {
        front.netProgress(Step::LoginOk);
        netC->send(sarac::net::encodeCargoRequest(), sarac::net::Delivery::Reliable);  // original 0x05
      }
      if (netState == Client::State::Rejected) {
        using R = sarac::net::RejectReason;
        const R why = netC->rejection().reason;
        front.netProgress(Step::LoginFailed, netC->rejection().text);
        front.setLoginNote(why == R::BadPassword       ? "login.wrong"
                           : why == R::TooManyAttempts ? "login.limit"
                           : why == R::Version         ? "login.version"
                           : why == R::NameInUse       ? "login.inuse"
                                                       : "");
        if (why == R::BadPassword && !netPasswordFromFile) {
          sarac::net::auth::wipe(netPassword);
          netPasswordName.clear();
        }
      }
      if (netState == Client::State::Closed) {
        if (before == Client::State::Connecting) {
          front.netProgress(Step::ConnectFailed, netC->closeReason());
          front.setLoginNote(netC->hostUnknown() ? "login.host" : "login.noanswer");
        }
        else if (before == Client::State::LoggingIn || before == Client::State::NeedPassword) front.netProgress(Step::LoginFailed, netC->closeReason());
      }
      static const char* kNames[] = {"idle", "connecting", "logging in", "online", "rejected", "closed", "waiting for the password"};
      std::fprintf(stderr, "net: %s", kNames[int(netState)]);
      if (netState == Client::State::Online) std::fprintf(stderr, " (station %u)", netC->welcome().station);
      if (netState == Client::State::Rejected) std::fprintf(stderr, " (%s)", netC->rejection().text.c_str());
      if (netState == Client::State::Closed) std::fprintf(stderr, " (%s)", netC->closeReason().c_str());
      std::fprintf(stderr, "\n");
    }
    if (netState == Client::State::Online && !netEntered && netC->gameInfo().gameMode != 0 && netC->startInfoDone() &&
        front.state() == FrontEnd::State::NetEnter) {  // 0x8C: Main 0x47602f waits for DAT_006427f4  // GameInfo follows the Welcome: start the game the server plays
      const uint8_t gm = netC->gameInfo().gameMode;
      netEntered = true;
      front.netOnline(gm == 1 ? GameMode::TeamCombat : gm == 2 ? GameMode::FreeForAll : GameMode::Full);
    }
    // login answer -> FUN_004a2380: Player +0x3D2 / +0x3D0 / +0x3D4 from the record (known players, Welcome v40)
    if (netState == Client::State::Online && netEntered && world && world.get() != netCountersWorld) {
      const auto& wl = netC->welcome();
      if (!wl.newPlayer) world->setOwnCounters(wl.kills, wl.downed, wl.crashes);
      netCountersWorld = world.get();
    }
    const bool atSea = world && front.seaPlaced();
    if (netState == Client::State::Online) {  // city prices: on entering a city (City_DepartmentHandler 0xD with reset)
      int sel = front.currentCitySel();            // and every 30 s while +0x3C1 is set (FUN_004426e0 -> FUN_004aeb50)
      // A245: docked at an outpost / a refinery while the table is not valid, the department waits for it
      // (FUN_00477430 / FUN_00477610 / FUN_0047a280 / FUN_004789a0 poll *DAT_00642824 each frame); **assumption**:
      // OpenSARAC asks for the prices of Player_CurrentCity (FUN_004bff40: outpost owner, at sea +0x3CE) meanwhile,
      // as FUN_004cb180 / FUN_004f4cc0 do (FUN_004aeb50(0, -1)), so the wait cannot last
      if (sel == 0 && atSea && !sarac::economy().valid) {
        if (const int o = world->dockableOutpost(); o >= 0) sel = world->outpostOwner(o);
        else if (world->dockableRefinery() >= 0 || refineryKeyWait)
          sel = front.homeCity > 0 ? front.homeCity : front.player.lastHome > 0 ? front.player.lastHome : 1;
      }
      if (sel > 0 && (sel != netPricesCity || now - netPricesAt > 30000)) {
        if (sel != netPricesCity) sarac::economy().valid = false;
        netC->send(sarac::net::encode(sarac::net::CityPricesRequest{uint8_t(sel)}), sarac::net::Delivery::Reliable);
        netPricesAt = now;
      }
      netPricesCity = sel;
    }
    // game messages of the server: damage from other players, destruction notices, team scores
    const uint16_t me = netC->welcome().station;
    for (const auto& msg : netC->takeInbox()) {
      const auto type = sarac::net::peekType(msg);
      if (type && *type == sarac::net::MsgType::CityPrices) {  // 0x1F -> FUN_004a45a0: table, refresh when changed
        if (auto p = sarac::net::decodeCityPrices(msg); p && sarac::setEconomy(p->city, p->buy, p->sell))
          front.pricesChanged();
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryState) {  // 0x4B / 0x54 -> FUN_004a62d0 / FUN_004a6ab0
        if (auto m = sarac::net::decodeRefineryState(msg); m && world) {
          std::vector<sarac::World::NetPlace> pl;
          for (const auto& p : m->places) pl.push_back({p.level, int(p.damage), (long long)p.ageS});
          world->applyRefinery(m->refinery, m->owner, m->city, m->name, pl, m->account, m->autoTransport != 0);
          world->setRefineryName(m->refinery, m->refName);  // 0x7C (FUN_004a8070 -> FUN_00517b50)
          if (m->owner == 3) front.refinerySold(m->refinery);  // 0x4E after the own 0x80
          if (front.state() == FrontEnd::State::Refinery && front.refinery.index == m->refinery) front.refreshRefinery();
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::WarFlags) {  // 0x26 -> FUN_004a4b80
        if (auto m = sarac::net::decodeWarFlags(msg); m && world) {
          world->applyWarFlags(m->war, netWarsKnown);
          netWarsKnown = true;
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryAccount) {  // 0x5B -> FUN_004a7280 / 0x5C -> FUN_004a72f0
        if (auto m = sarac::net::decodeRefineryAccount(msg)) front.refineryAccountAnswer(m->refinery, m->kind == 1, m->amount);
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryStock) {  // 0x4D / 0x48
        if (auto m = sarac::net::decodeRefineryStock(msg); m && !m->request) {
          front.stockReceived(m->refinery, {m->regulators[0], m->regulators[1], m->regulators[2], m->regulators[3]}, m->goods);
          auto orders = [](const std::vector<sarac::net::FactoryEntry>& v) {
            std::vector<sarac::RefineryOrder> o;
            for (const auto& e : v) o.push_back({e.item, e.count, e.mask});
            return o;
          };
          front.factoryReceived(m->refinery, m->autoProduction != 0, {m->points[0], m->points[1], m->points[2], m->points[3]},
                                orders(m->queue), orders(m->produced));
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefinerySellInfo) {  // 0x5E
        if (auto m = sarac::net::decodeRefinerySellInfo(msg)) {
          front.sellInfoReceived(m->refinery, m->cityOwned != 0, m->account, m->total,
                                 {m->regulators[0], m->regulators[1], m->regulators[2], m->regulators[3]});
          std::vector<sarac::RefineryOrder> pieces;
          for (const auto& e : m->produced) pieces.push_back({e.item, e.count, e.mask});
          front.foreignProducedReceived(m->refinery, pieces);
        }
        continue;
      }
      // A264: animals
      if (type && *type == sarac::net::MsgType::AnimalAttack) {  // 0x12 / 0x22 / 0x14 / 0x95
        if (auto m = sarac::net::decodeAnimalAttack(msg); m && world)
          world->applyAnimalAttack(m->kind, m->animal, m->station,
                                   int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
        continue;
      }
      if (type && *type == sarac::net::MsgType::AnimalKilled) {  // 0x13 -> FUN_004a4180
        if (auto m = sarac::net::decodeAnimalKilled(msg); m && world && m->station != me)
          world->applyAnimalKilled(m->animal, m->shredded,
                                   int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
        continue;
      }
      if (type && *type == sarac::net::MsgType::AnimalEvent) {  // 0x35 / 0x2C / 0xBB
        if (auto m = sarac::net::decodeAnimalEvent(msg); m && world)
          world->applyAnimalEvent(m->kind, m->animal, m->station, m->value,
                                  int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
        continue;
      }
      if (type && *type == sarac::net::MsgType::AnimalSquareInfo) {  // 0x38 -> FUN_004a5a50
        if (auto m = sarac::net::decodeAnimalSquareInfo(msg); m && world)
          world->applyAnimalSquare(m->first, m->ages.data(), int(m->ages.size()));
        continue;
      }
      // A265: seabed objects of others, weapon effects, docking flights
      if (type && *type == sarac::net::MsgType::TerrainCells) {  // 0x19 (and one just taken, A265)
        if (auto m = sarac::net::decodeTerrainCells(msg); m && world)
          world->applyTerrainCells(m->area, m->cx, m->cz, m->radius, std::vector<long long>(m->keys.begin(), m->keys.end()));
        continue;
      }
      if (type && *type == sarac::net::MsgType::WeaponEffect) {  // 0x81 / 0x8A / 0xB0
        if (auto m = sarac::net::decodeWeaponEffect(msg); m && world) world->applyWeaponEffect(m->kind, m->station, m->value);
        continue;
      }
      if (type && *type == sarac::net::MsgType::Deposit) {  // 0x18 +1 / 0x19
        if (auto m = sarac::net::decodeDeposit(msg); m && world)
          world->applyDeposit(m->kind, m->id, m->item, sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])}, world->ownReport().pos),
                              m->points, m->home);
        continue;
      }
      if (type && *type == sarac::net::MsgType::LauncherShot) {  // 0xAE
        if (auto m = sarac::net::decodeLauncherShot(msg); m && world)
          world->launcherShotFrom(m->station, m->type, m->id, m->target == netC->welcome().station, m->stealth);
        continue;
      }
      if (type && *type == sarac::net::MsgType::CitySaracs) {  // 0x3E / 0x3F
        if (auto m = sarac::net::decodeCitySaracs(msg); m && world && cityLeave.waiting && m->city == cityLeave.sel) {
          for (const auto& p : m->pos)
            cityLeave.saracs.push_back(sarac::net::nearestImage({float(p[0]), float(p[1]), float(p[2])}, world->sub().pos));
          if (m->last) {  // FUN_004a5b10: count checked, FUN_004c0e10 picks the gate
            if (m->total == cityLeave.saracs.size())
              exitGateChosen = world->chooseExitGate(cityLeave.city, cityLeave.saracs);
            cityLeave.waiting = false;
          }
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::DockFlight) {  // 0x21
        if (auto m = sarac::net::decodeDockFlight(msg); m && world) world->applyDockFlight(m->inst, m->gate);
        continue;
      }
      // A263: police boats
      if (type && *type == sarac::net::MsgType::PoliceBoatState) {  // 0x28 / 0x9B / 0x29 / 0x2A
        if (auto m = sarac::net::decodePoliceBoatState(msg); m && world) {
          const int age = int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000));
          auto v = [](int16_t a, int16_t b, int16_t c) { return sarac::Vec3{a / 1024.0f, b / 1024.0f, c / 1024.0f}; };
          world->applyPoliceState(m->kind, m->city, m->boat, m->state, m->target,
                                  sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                                                           world->ownReport().pos),
                                  v(m->dir[0], m->dir[1], m->dir[2]), age);
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::PoliceDestroyed) {  // 0x3A -> FUN_004a5030
        if (auto m = sarac::net::decodePoliceDestroyed(msg); m && world)
          world->policeDestroyed(m->city, m->boat,
                                 int(std::clamp<int64_t>(netC->clock().serverTime(now) - m->time, 0, 600000)));
        continue;
      }
      // A262: outposts
      if (type && *type == sarac::net::MsgType::OutpostInfo) {  // 0x41 -> FUN_004a5b70
        if (auto m = sarac::net::decodeOutpostInfo(msg); m && !m->request && world) {
          std::vector<std::array<int, 4>> boxes;
          std::vector<std::string> names;
          for (const auto& p : m->platforms) {
            boxes.push_back({p.box, p.damage, p.playerCity, p.rank});
            names.push_back(p.name);
          }
          world->applyOutpostInfo(m->outpost, m->home, boxes, names);
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::OutpostBox) {  // 0x42 / 0x43 / 0x44 / 0x45
        if (auto m = sarac::net::decodeOutpostBox(msg); m && world) {
          const bool own = m->station == me;
          if (m->stage == 0) {
            world->outpostLaunch(m->outpost, m->platform, m->city, own, m->refused,
                                 sarac::Vec3{float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                                 {m->dir[0], m->dir[1], m->dir[2]});
          } else if (!m->refused) {  // 0x45 FUN_004a6040: nothing (the box is lost)
            world->applyOutpostBox(m->outpost, m->platform, m->city, m->damage, m->playerCity, m->rank, m->name);
          }
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::OutpostDamage) {  // 0x70 -> FUN_004a7a20
        if (auto m = sarac::net::decodeOutpostDamage(msg); m && world)
          if (world->applyOutpostDamage(m->outpost, m->platform, m->damage, m->destroyed) &&
              front.currentOutpost == m->outpost && front.state() == FrontEnd::State::Department)
            front.leaveDepartment();  // docked there: the department closes (dialog +0x6C = 0)
        continue;
      }
      if (type && *type == sarac::net::MsgType::OutpostMission) {  // 0x73 / 0x75
        if (auto m = sarac::net::decodeOutpostMission(msg); m && world) world->outpostMission(m->outpost, m->city, m->start);
        continue;
      }
      if (type && *type == sarac::net::MsgType::OutpostAlarm) {  // 0x8F
        if (auto m = sarac::net::decodeOutpostAlarm(msg); m && world) world->outpostAlarm(m->outpost);
        continue;
      }
      if (type && *type == sarac::net::MsgType::OutpostPlayer) {  // 0x7B
        if (auto m = sarac::net::decodeOutpostPlayer(msg); m && world)
          world->outpostPlayer(m->outpost, m->platform, m->city, m->rank);
        continue;
      }
      if (type && *type == sarac::net::MsgType::TowerFire) {  // 0x5F -> FUN_004a7340 (A261)
        if (auto m = sarac::net::decodeTowerFire(msg); m && world && m->target == me)
          world->towerFire(m->refinery, m->place, m->upgrades);
        continue;
      }
      if (type && *type == sarac::net::MsgType::PoliceFire) {  // own: the server's police shot
        if (auto m = sarac::net::decodePoliceFire(msg); m && world && m->target == me) {
          const sarac::Vec3 p = sarac::net::nearestImage({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])},
                                                         world->ownReport().pos);
          world->policeFire(m->city, m->boat, p, sarac::Vec3{m->dir[0] / 1024.0f, m->dir[1] / 1024.0f, m->dir[2] / 1024.0f});
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::TowerKill) {  // 0x8D -> FUN_004a8890: kills + 1
        if (auto m = sarac::net::decodeTowerKill(msg); m && world) world->towerKilledPlayer();
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryUpgradePrices) {  // 0x83 -> FUN_004a82e0
        if (auto m = sarac::net::decodeRefineryUpgradePrices(msg)) {
          const bool own = world && m->refinery < world->refineries().refineries.size() &&
                           world->refineries().refineries[m->refinery].state == 1;
          std::array<int, 6> p{};
          for (int i = 0; i < 6; ++i) p[size_t(i)] = m->prices[size_t(i)];
          front.upgradePricesReceived(m->refinery, p, own);
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryName) {  // 0xA3 -> FUN_004a8e30 -> camera dialog event 0x17
        if (auto m = sarac::net::decodeRefineryName(msg); m && world && netCamName.first == m->refinery) {
          if (m->result == 0) {  // FUN_004d7b30 0x17 param 0: the camera is made (the name came with RefineryState)
            world->addCamera(netCamName.second);
          } else if (m->result == 1) {  // FUN_004d96e0: the name is taken
            char line[160];
            std::snprintf(line, sizeof line, front.catalog().text(389).c_str(), netCamName.second.c_str());
            world->showNetMessage(line);
          } else {  // not the owner: DLG_G_OK with text 625
            world->showNetMessage(front.catalog().text(625));
          }
          front.setCameras(front.player.cameras);
          netCamName = {-1, {}};
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::MoneyTransfer) {  // 0x25 kind 1 FUN_004a49a0 / 0x24 FUN_004efb10
        if (auto m = sarac::net::decodeMoneyTransfer(msg)) front.transferResult(m->result, m->amount, m->name);
        continue;
      }
      if (type && *type == sarac::net::MsgType::Camera) {  // 0x9E at the login
        if (auto m = sarac::net::decodeCamera(msg); m && m->kind == 2) {
          front.player.cameras.clear();  // online the server's list (A257)
          for (const auto& e : m->cameras) front.player.cameras.push_back(sarac::net::fromCameraEntry(e));
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::UpgradeLicence) {  // 0x88 / login data -> FUN_00516560
        if (auto m = sarac::net::decodeUpgradeLicence(msg)) front.setLicences(m->bits);
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryMailbox) {  // 0x63 -> FUN_004a7500
        if (auto m = sarac::net::decodeRefineryMailbox(msg); m && !m->request) {
          std::vector<FrontEnd::MailLine> lines;
          for (const auto& l : m->lines) lines.push_back({l.time, l.name, l.text});
          front.mailboxReceived(m->refinery, lines);
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryAlarm) {  // 0x8E -> FUN_004a88a0
        if (auto m = sarac::net::decodeRefineryAlarm(msg); m && world) world->refineryAttacked(m->refinery);
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryRepair) continue;  // 0x64 echo / 0x65 / 0x67: the state follows
      if (type && *type == sarac::net::MsgType::TransportInfo) {  // 0x6A / 0x69 / 0x6E / 0x9F / 0x6C / 0x78
        auto m = sarac::net::decodeTransportInfo(msg);
        if (!m || !world) continue;
        if (m->kind <= 1) {  // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960
          const bool fresh = world->startTransportNet(m->id, m->refinery, m->city, m->ageMs, (m->flags & 0x40) != 0);
          const auto& refs = world->refineries().refineries;
          if (fresh && m->kind == 0 && m->refinery < refs.size()) {
            const sarac::Refinery& rf = refs[m->refinery];
            auto fmt = [](std::string f, const std::string& a) {
              if (const auto p = f.find("%s"); p != std::string::npos) f.replace(p, 2, a);
              return f;
            };
            // text 390 (map square) to the players of the target city or of the refinery's city (Refinery_OwnerCity
            // FUN_00517520: own -> Player +0x3C1, other player / city -> +0x5C; asm 0x4a7727..0x4a7740)
            const int refCity = rf.state == 1 ? front.homeCity : rf.state == 2 || rf.state == 3 ? rf.ownerCity : -1;
            if (m->city == front.homeCity || refCity == front.homeCity) {
              const std::string sq = world->mapSquare(float(rf.x), float(rf.z));
              char buf[256];
              std::snprintf(buf, sizeof buf, front.catalog().text(390).c_str(), world->cityNameBySel(m->city).c_str(),
                            sq.size() > 0 ? sq[0] : ' ', sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
              world->showNetMessage(buf);
            }
            if ((m->flags & 0x60) == 0x60)  // the owner's automatic transport: texts 342 / 343 for 5000 ms (afterwards)
              world->showNetMessage(fmt(front.catalog().text(342), world->cityNameBySel(m->city)) + " " +
                                    fmt(front.catalog().text(343), rf.name));
          }
        } else if (m->kind == 2) {  // 0x6E FUN_004a79f0 -> FUN_00552bd0: the way time back (0x6F)
          if (const int ms = world->transportWayMs(m->id); ms > 0)
            netC->send(sarac::net::encode(sarac::net::TransportReport{1, m->id, 0, 0, ms, 0}), sarac::net::Delivery::Reliable);
        } else if (m->kind == 3) {
          world->transportAttacked(m->id);
        } else {
          world->transportDestroyedNet(m->id, m->goods);
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::RefineryBox) {  // 0x50 / 0x52 -> FUN_004a6770 / FUN_004a6a10
        if (auto m = sarac::net::decodeRefineryBox(msg); m && m->refused && world)
          world->refineryBoxRefused(m->refinery, m->place, m->level);
        continue;
      }
      if (type && *type == sarac::net::MsgType::Score) {  // 0x91: the server's score (Player +0x3C4)
        if (auto m = sarac::net::decodeScore(msg)) front.player.points = m->score;
        continue;
      }
      if (type && *type == sarac::net::MsgType::Money) {  // 0x25 FUN_004a49a0 / 0xA5 FUN_004a8e70
        if (auto m = sarac::net::decodeMoney(msg)) {
          front.moneyReceived(m->source, m->kind, m->amount, m->time, m->name);
          // FUN_004a49a0 case 5: at sea (DAT_005dbd44 == 0) the salary box 669/670 for 3000 ms (FUN_0043a880)
          if (m->source == 0x25 && m->kind == 5 && world && front.state() == sarac::FrontEnd::State::World)
            world->showNetMessage(front.catalog().text(669) + "\n" + front.catalog().text(670));
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::CityMission) {  // 0x72 FUN_004a7ae0 / 0x74 FUN_004a7b50
        if (auto m = sarac::net::decodeCityMission(msg)) {
          if (m->done) sarac::removeMission(m->city, m->item);
          else sarac::setMission({m->city, m->item, m->price, m->amount});
          if (world) world->radioMut().refreshNews();  // Radio_RefreshNews FUN_0041f9f0: text 259 of the city news
        }
        continue;
      }
      if (type && *type == sarac::net::MsgType::CityInfo) {  // original 0x0E -> FUN_004a80e0 (city +0x160 / +0x164)
        if (auto c = sarac::net::decodeCityInfo(msg))
          for (int k = 1; k <= 4; ++k) front.cityMembers[k] = c->members[k];
        continue;
      }
      if (type && *type == sarac::net::MsgType::CargoState) {  // original 0x04 -> FUN_004a47e0
        if (auto c = sarac::net::decodeCargoState(msg)) {
          if (int(c->shipClass) != front.player.shipClass) {
            front.player.shipClass = c->shipClass;
            front.loadShip();
          }
          const sarac::inv::Items items = sarac::net::fromCargo(*c);
          if (sarac::inv::apply(front.player, front.catalog(), items)) {
            front.player.credits = c->credits;
            // the server's ship parts (none known yet: the own ones are reported with the next change)
            if (c->hasShip && !sarac::inv::applyShip(front.player, front.catalog(), sarac::net::fromShipEntries(c->ship)))
              std::fprintf(stderr, "net: server ship parts do not fit the ship\n");
            netShipLast = c->hasShip ? sarac::inv::shipOf(front.player) : sarac::inv::Ship{};
            netCargoLast = sarac::inv::itemsOf(front.player);
            netCreditsLast = front.player.credits;
            netClassLast = front.player.shipClass;
            netCargoReady = true;
          } else {
            std::fprintf(stderr, "net: server inventory does not fit the cargo space\n");
          }
        }
        continue;
      }
      if (!type || !world) continue;
      if (*type == sarac::net::MsgType::HitsTaken) {
        if (auto h = sarac::net::decodeHits(msg, true)) {
          if (atSea)
            for (const auto& e : h->entries) world->applyRemoteHit(h->station, netC->peerName(h->station), e.kind, e.value, e.amount);
          netHitsApplied = std::max(netHitsApplied, h->seq);  // confirmed with the next cargo report
        }
      } else if (*type == sarac::net::MsgType::KillNotice) {
        if (auto n = sarac::net::decodeKillNotice(msg)) {
          // texts 40 "hat Dich zerstört", 41 "Du bist abgestürzt", 150 "Du tötetest"; third parties: own wording (A211)
          std::string t;
          if (n->victim == me) t = n->shooter ? n->shooterName + " " + world->text(40)
                                              : n->cause == 0x0E || n->cause == 0x12 ? world->text(41) : std::string();
          else if (n->shooter == me) t = world->text(150) + " " + n->victimName;
          else if (n->shooter) t = n->shooterName + " hat " + n->victimName + " zerst\xF6rt";
          else if (n->cause >= 0x0E) t = n->victimName + " wurde zerst\xF6rt";
          if (!t.empty()) world->showNetMessage(t);
          const auto peer = netC->peers().find(n->shooter);  // the shooter's team: his record +0x2BC (city)
          if (n->victim == me && atSea) world->serverDestroyed();  // the server's damage book destroyed it
          world->noteKillNotice(n->cause, n->shooter != 0, n->shooter == me, n->victim == me,
                                peer == netC->peers().end() ? 0 : int(peer->second.city));
        }
      } else if (*type == sarac::net::MsgType::WeaponEnded) {
        if (auto e = sarac::net::decodeWeaponEnded(msg); e && atSea)  // original 0x0F -> FUN_004a3290
          world->remoteWeaponEnded(e->station, e->type, e->id,
                                   sarac::net::nearestImage({float(e->pos[0]), float(e->pos[1]), float(e->pos[2])},
                                                            world->ownReport().pos));
      } else if (*type == sarac::net::MsgType::Mines) {  // the server's mines in sight (A216)
        if (auto l = sarac::net::decodeMineList(msg)) {  // also in the city: the server does not repeat them
          std::vector<World::ServerMine> ms;
          for (const auto& e : l->mines)
            ms.push_back({e.id, e.owner, e.kind,
                          sarac::net::nearestImage({float(e.pos[0]), float(e.pos[1]), float(e.pos[2])},
                                                   world->ownReport().pos),
                          (e.flags & sarac::net::MineManual) != 0, (e.flags & sarac::net::MineStealth) != 0,
                          (e.flags & sarac::net::MineFixed) != 0});
          world->applyServerMines(ms);
        }
      } else if (*type == sarac::net::MsgType::MineGone) {
        if (auto g = sarac::net::decodeMineGone(msg))
          world->serverMineGone(g->id,
                                sarac::net::nearestImage({float(g->pos[0]), float(g->pos[1]), float(g->pos[2])},
                                                         world->ownReport().pos),
                                g->exploded);
      } else if (*type == sarac::net::MsgType::DockRequest) {  // 0x1C -> FUN_004c0130
        if (auto d = sarac::net::decodeDockRequest(msg); d && atSea) {
          const Vec3 p = sarac::net::nearestImage({float(d->pos[0]), float(d->pos[1]), float(d->pos[2])},
                                                  world->ownReport().pos);
          sarac::DockPose pose;
          pose.pos[0] = int(p.x);
          pose.pos[1] = int(p.y);
          pose.pos[2] = int(p.z);
          for (int k = 0; k < 3; ++k) {
            pose.fwd[k] = d->fwd[k];
            pose.up[k] = d->up[k];
          }
          world->dockRequestFrom(d->station, pose);
        }
      } else if (*type == sarac::net::MsgType::DockAccept) {  // 0x1D -> FUN_004c0610
        if (auto d = sarac::net::decodeDockAccept(msg); d && atSea) world->dockAcceptFrom(d->station);
      } else if (*type == sarac::net::MsgType::DockRelease) {  // 0xB8 -> FUN_004aa570
        if (auto d = sarac::net::decodeDockRelease(msg); d && atSea) world->dockReleaseFrom(d->station);
      } else if (*type == sarac::net::MsgType::TowRequest) {  // 0xA7 -> FUN_004a8ef0
        if (auto d = sarac::net::decodeTowRequest(msg); d && atSea) world->towRequestFrom(d->station);
      } else if (*type == sarac::net::MsgType::TowAnswer) {  // 0xA8 FUN_004a8f80 / 0xA9 FUN_004a8ff0
        if (auto d = sarac::net::decodeTowAnswer(msg); d && atSea) world->towAnswerFrom(d->station, d->accept);
      } else if (*type == sarac::net::MsgType::CityEntered) {  // 0x01 exit code 3 -> FUN_004a33c0
        if (auto d = sarac::net::decodeCityEntered(msg); d && atSea) {
          world->cityEnteredBy(d->station, d->city);
          world->ownerLeft(d->station);  // A215: 0x01 -> his copies end (torpedo copies explode)
        }
      } else if (*type == sarac::net::MsgType::TowRelease) {  // 0x2D -> FUN_004a5120
        if (auto d = sarac::net::decodeTowRelease(msg); d && atSea) world->towReleaseFrom(d->station);
      } else if (*type == sarac::net::MsgType::ChatRelay) {  // 0x08 -> Chat_AddMessage FUN_0041c740 (sender station)
        if (auto c = sarac::net::decodeChatRelay(msg); c && world) {
          world->radioReceive(c->channel, c->name, c->text, c->station);
          front.radioRefresh();  // radio screen open: FUN_004e7180 on every new message
          front.tradeRefresh();  // trade dialog open: FUN_004ed820(1000, 1000) from Chat_AddMessage (0x41c9d3)
        }
      } else if (*type == sarac::net::MsgType::Trade) {  // 0x2F..0x34 -> FUN_004a58d0..FUN_004a59c0 (React6)
        if (auto t = sarac::net::decodeTrade(msg); t && world && t->station == world->trade().partner()) {
          const auto& e = t->item;
          world->trade().receive(front.player, {t->kind, t->answer, t->amount,
                                                {e.bay, e.id, e.state, e.fill, e.ammo, e.damage, e.upgrades, e.packed}},
                                 int64_t(SDL_GetTicks()));
        }
      } else if (*type == sarac::net::MsgType::ChatPrivate) {  // 0x17 -> FUN_004a4260 -> FUN_0041ebb0
        if (auto c = sarac::net::decodeChatPrivate(msg); c && world) {
          // FUN_0041ebb0 (A237): "a dialog is open" = any front-end screen but the cockpit; at sea = not in a
          // city (+0x3CC); at an outpost (+0x3CD) every invitation is refused with kind 2
          front.setPrivateChat(&world->radioMut(), &world->privateChat());
          world->privateChat().receive(c->station, c->kind, c->room, c->name, int64_t(SDL_GetTicks()),
                                       front.privateDialogOpen(), world->jammed(), front.radioAtSea(),
                                       front.radioAtOutpost());
          front.radioRefresh();
        }
      } else if (*type == sarac::net::MsgType::ChatMember) {  // 0xB1 / 0xB2 -> FUN_004a9230 / FUN_004a92a0
        if (auto c = sarac::net::decodeChatMember(msg); c && world) {
          world->privateMember(c->station, c->name, c->joined != 0);
          front.radioRefresh();
        }
      } else if (*type == sarac::net::MsgType::ChatFound) {  // 0xB4 -> FUN_004a9310 -> event 0x2A (station)
        if (auto c = sarac::net::decodeChatFound(msg)) front.radioSearchAnswer(c->station, false);
      } else if (*type == sarac::net::MsgType::ChatNotFound) {  // 0xB5 -> FUN_004a9360 -> event 0x2A (0)
        if (auto c = sarac::net::decodeChatNotFound(msg)) front.radioSearchAnswer(0, c->busy != 0);
      } else if (*type == sarac::net::MsgType::ScoreList) {  // 0x23 answer + 0x11 kind 0 -> FUN_004c4c10
        if (auto l = sarac::net::decodeScoreList(msg)) {
          std::vector<FrontEnd::ScoreEntry> e;
          for (const auto& x : l->entries) e.push_back({x.name, x.rank, x.kills, x.downed, x.crashes, x.points});
          front.scoresReceived(e);
        }
      } else if (*type == sarac::net::MsgType::TeamScores) {
        if (auto s = sarac::net::decodeTeamScores(msg)) {  // 0x7E -> city +0x170/+0x174/+0x178 (Socrates mode 6)
          std::array<std::array<int, 3>, 4> t{};
          for (int k = 0; k < 4; ++k) t[size_t(k)] = {s->team[k].kills, s->team[k].losses, s->team[k].crashes};
          world->setTeamScores(t);
        }
      }
    }
    if (world && netC->state() == Client::State::Online) {
      // combat game (team combat 1 / free for all 2): arena from the server, start at a random free place in it
      // (Game_StartMode FUN_00475350, FUN_004a8110 -> FUN_00422460, FUN_004c0f00); docs/gameplay/24_multiplayer.md
      if (const auto& gi = netC->gameInfo(); (gi.gameMode == 1 || gi.gameMode == 2) && gi.dx > 0 && !world->combat()) {
        world->setCombatArena(gi.x0, gi.z0, gi.dx, gi.dz);
        world->setCombatWars(gi.gameMode, world->homeSelId());
        world->placeInArena();
      }
      // Net_SendDestroyed FUN_004ab7e0: exit code from the shooter and the damage type of the destroying hit
      uint16_t shooter = 0;
      if (int type = 10; world->takeDestroyedReport(shooter, type))
        netC->send(sarac::net::encode(sarac::net::destroyedReport(shooter == me ? 0 : shooter, type)),
                   sarac::net::Delivery::Reliable);
      // FUN_004ab7e0 case 0x11: 0x8D for a tower of another player's refinery (OpenSARAC after the destruction: the
      // server checks it against that)
      if (int tr = -1; world->takeTowerKill(tr) && tr >= 0 && tr < 256)
        netC->send(sarac::net::encode(sarac::net::TowerKill{uint8_t(tr), 0}), sarac::net::Delivery::Reliable);
      std::map<uint16_t, sarac::net::Hits> out;
      for (const auto& h : world->takeRemoteHits()) {
        auto& b = out[h.station];
        b.station = h.station;
        b.entries.push_back({uint8_t(h.kind), uint8_t(h.origin), uint8_t(h.zone), uint8_t(h.amount)});
        if (b.entries.size() == sarac::net::kMaxHitEntries) {
          netC->send(sarac::net::encode(b, false), sarac::net::Delivery::Reliable);
          b.entries.clear();
        }
      }
      for (auto& [st, b] : out)
        if (!b.entries.empty()) netC->send(sarac::net::encode(b, false), sarac::net::Delivery::Reliable);
      // environment damage the world dealt to the own SARAC, for the server's damage book - after
      // the ram hits (an own ram damage follows the server's acceptance of the ram)
      for (const auto& e : world->takeEnvHits())
        netC->send(sarac::net::encode(sarac::net::EnvHit{uint8_t(e.source), uint8_t(e.ref), uint8_t(e.kind),
                                                         uint8_t(e.zone), uint8_t(std::clamp(e.amount, 0, 255))}),
                   sarac::net::Delivery::Reliable);
      world->setNetMines(true);  // the server owns the mines while online (A216)
      for (const World::MineLaunch& l : world->takeMinesLaid()) {
        sarac::net::MineLay m;
        m.kind = uint8_t(l.kind);
        m.pos[0] = sarac::net::wrapWorld(l.pos.x);
        m.pos[1] = int32_t(std::lround(l.pos.y));
        m.pos[2] = sarac::net::wrapWorld(l.pos.z);
        m.yaw = sarac::net::packAngle(l.yaw);
        m.hspeed = uint16_t(std::clamp(l.hspeed, 0, 65535));
        m.damage = uint8_t(std::clamp(l.damage, 0, 255));
        m.flags = uint8_t((l.manual ? sarac::net::MineManual : 0) | (l.smart ? sarac::net::MineSmart : 0) |
                          (l.stealth ? sarac::net::MineStealth : 0));
        netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
      if (world->takeMineIgnite()) netC->send(sarac::net::encodeMineIgnite(), sarac::net::Delivery::Reliable);
      for (const World::DockMessage& d : world->takeDockMessages()) {  // 0x1C / 0x1D / 0xB8
        if (d.kind == 0) {
          sarac::net::DockRequest r;
          r.station = d.station;
          r.pos[0] = sarac::net::wrapWorld(float(d.pose.pos[0]));
          r.pos[1] = d.pose.pos[1];
          r.pos[2] = sarac::net::wrapWorld(float(d.pose.pos[2]));
          for (int k = 0; k < 3; ++k) {
            r.fwd[k] = int16_t(std::clamp(d.pose.fwd[k], -1024, 1024));
            r.up[k] = int16_t(std::clamp(d.pose.up[k], -1024, 1024));
          }
          netC->send(sarac::net::encode(r), sarac::net::Delivery::Reliable);
        } else if (d.kind == 1) {
          netC->send(sarac::net::encode(sarac::net::DockAccept{d.station}), sarac::net::Delivery::Reliable);
        } else {
          netC->send(sarac::net::encode(sarac::net::DockRelease{d.station}), sarac::net::Delivery::Reliable);
        }
      }
      for (const World::TowMessage& t : world->takeTowMessages()) {  // 0xA7 / 0xA8 / 0xA9 / 0x2D
        if (t.kind == 0) netC->send(sarac::net::encode(sarac::net::TowRequest{t.station}), sarac::net::Delivery::Reliable);
        else if (t.kind == 3) netC->send(sarac::net::encode(sarac::net::TowRelease{t.station}), sarac::net::Delivery::Reliable);
        else netC->send(sarac::net::encode(sarac::net::TowAnswer{t.station, t.kind == 1}), sarac::net::Delivery::Reliable);
      }
      for (const auto& k : world->takePickups())  // before the cargo that holds the object
        netC->send(sarac::net::encode(sarac::net::Pickup{k.key, int16_t(k.item)}), sarac::net::Delivery::Reliable);
      for (const auto& r : world->takeTransportReports())  // 0x6B / 0x99 / 0x7A
        netC->send(sarac::net::encode(sarac::net::TransportReport{uint8_t(r.kind), r.id, 0, 0, r.value, r.mine}),
                   sarac::net::Delivery::Reliable);
      if (!netTransportsAsked) {  // 0x68 FUN_004ad150: the ships in flight for this world
        netTransportsAsked = true;
        netC->send(sarac::net::encode(sarac::net::TransportReport{5, 0, 0, 0, 0, 0}), sarac::net::Delivery::Reliable);
      }
      for (const WeaponGone& g : world->takeWeaponsGone()) {  // original 0x0F (FUN_004ac130)
        sarac::net::WeaponEnded e{0, g.type, g.id, {sarac::net::wrapWorld(g.pos.x), int32_t(std::lround(g.pos.y)),
                                                    sarac::net::wrapWorld(g.pos.z)}};
        netC->send(sarac::net::encode(e), sarac::net::Delivery::Reliable);
      }
      world->setNetChat(true);
      world->setRadioInCity(!front.radioAtSea());  // DAT_005dbd44: the city screens incl. the agents' room
      for (int k = 0; k < 6; ++k)  // FUN_0041c390 / FUN_0041e9a0 / FUN_0041ebb0 6/7 -> FUN_004ac2a0: 0x16 if changed
        if (world->radio().slotChannel(k) != netChatSlots[size_t(k)]) {
          netChatSlots[size_t(k)] = world->radio().slotChannel(k);
          netC->send(sarac::net::encode(sarac::net::ChatChannel{uint8_t(k), uint16_t(netChatSlots[size_t(k)])}),
                     sarac::net::Delivery::Reliable);
        }
      for (const auto& [ch, text] : world->takeRadioOut())  // FUN_004ac240: 0x08
        netC->send(sarac::net::encode(sarac::net::ChatSay{uint16_t(ch), text}), sarac::net::Delivery::Reliable);
      {  // trade with the docked partner: 0x2F..0x34 out (before the cargo report, so the server knows the answer first)
        sarac::Trade& tr = world->trade();
        tr.tick(int64_t(SDL_GetTicks()));
        for (const auto& o : tr.takeOut())
          netC->send(sarac::net::encode(sarac::net::Trade{uint16_t(tr.partner()), uint8_t(o.kind), uint8_t(o.answer),
                                                         o.amount, sarac::net::toCargo(0, 0, {o.item}).items[0]}),
                     sarac::net::Delivery::Reliable);
        // mode 0x4002 (Player_DockRequested / the accepted request): the trade dialog opens; undocked: it closes
        if (tr.isOpen() && !front.tradeScreen() && front.state() == FrontEnd::State::World) {
          FrontEnd::TradeLink l;
          l.trade = &tr;
          if (const sarac::Radio::Person* p = world->radio().person(tr.partner())) l.partnerName = p->name;
          l.lines = [&] { return world->tradeLines(); };
          l.say = [&](const std::string& t) { world->tradeSay(t); };
          l.undock = [&] { if (world->dockingDevice()) world->toggleDockingDevice(false); };
          l.now = [] { return int64_t(SDL_GetTicks()); };
          front.openTradeAtSea(l);
        } else if (!tr.isOpen() && front.tradeScreen()) {
          front.leaveSeaCargo();
        } else if (front.tradeScreen() && tr.takeChanged()) {
          front.tradeRefresh();
        }
      }
      {  // private chat: timer (FUN_0041f010), 0x17 out (FUN_004ac2d0), cockpit messages (FUN_0043a880)
        sarac::PrivateChat& pc = world->privateChat();
        pc.tick(int64_t(SDL_GetTicks()));
        for (const auto& o : pc.takeOut())
          netC->send(sarac::net::encode(sarac::net::ChatPrivate{uint16_t(o.station), uint8_t(o.kind), uint16_t(o.room), {}}),
                     sarac::net::Delivery::Reliable);
        const auto n = pc.takeNotice();
        if (!n.text.empty()) {
          if (n.ms > 0) showMsg(n.text, uint64_t(n.ms), false);
          else if (front.privateDialogOpen()) front.showOkBox(n.text);  // FUN_004797e0 over the open dialog
        }
        if (!pc.cockpitQuestion() && worldMsgQuestion) { worldMsg.clear(); worldMsgQuestion = false; }
        if (pc.cockpitQuestion()) worldMsgQuestion = true;
        front.radioPrivatePoll();
      }
      // persons of the radio: the original asks with 0x10 for a new one (FUN_0041c620 -> FUN_004ab6c0) and enters the
      // answer 0x11 (bit 1) with FUN_0041c440; here the PlayerInfo of every station is known already (A234)
      {
        std::vector<std::tuple<int, std::string, int, int>> upd;
        for (const auto& p : world->radio().persons()) {
          if (p.id <= 0 || p.id >= Radio::kSavedId) continue;
          auto it = netC->peers().find(uint16_t(p.id));
          if (it == netC->peers().end()) continue;
          if (p.name != it->second.name || p.city != it->second.city || p.rank != it->second.rank)
            upd.emplace_back(p.id, it->second.name, it->second.city, it->second.rank);
        }
        for (const auto& [id, n, c, r] : upd) world->radioMut().setPersonInfo(id, n, c, r);
        if (!upd.empty()) front.radioRefresh();
      }
    }
    if (netC->state() == Client::State::Online) {  // city joined: exit code 3 before the cargo with the new credits
      for (int c : front.cityJoins)
        if (c >= 1 && c <= 4)
          netC->send(sarac::net::encode(sarac::net::Destroyed{0, sarac::net::CauseJoinCity, uint8_t(c)}),
                     sarac::net::Delivery::Reliable);
      front.cityJoins.clear();
      for (const auto& c : front.cityTrades) {  // original 0x20 right after the trade, before the cargo report
        sarac::net::CityTrade m;
        m.kind = uint8_t(c.t.kind);
        m.city = uint8_t(c.city);
        for (int k = 0; k < 4; ++k) m.parts[size_t(k)] = c.t.parts[size_t(k)];
        m.item = int16_t(c.t.item);
        m.slot = int16_t(c.t.slot);
        m.ammo = int16_t(c.t.ammo);
        m.fill = c.t.fill;
        m.amount = c.t.amount;
        m.price = c.t.price;
        m.outpost = uint8_t(std::clamp(c.outpost, 0, 12));  // byte 3 bits 4..7
        if (m.city >= 1 && m.city <= 6) netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
      }
      if (world)  // 0x4F / 0x51 / 0x53 (FUN_004acdd0 / FUN_004ace30 / FUN_004acea0), before the cargo report
        for (const auto& q : world->takeRefineryNet()) {
          if (q.refinery < 0 || q.refinery > 255 || q.place < 0 || q.place > 255) continue;
          if (q.kind == 3)  // 0x64 / 0x66 (FUN_004ad0f0 / FUN_004ad120)
            netC->send(sarac::net::encode(sarac::net::RefineryRepair{uint8_t(q.refinery), uint8_t(q.place), 0}),
                       sarac::net::Delivery::Reliable);
          else if (q.kind == 2)
            netC->send(sarac::net::encode(sarac::net::RefineryDamage{uint8_t(q.refinery), uint8_t(q.place),
                                                                      uint8_t(std::clamp(q.damage, 1, 255))}),
                       sarac::net::Delivery::Reliable);
          else
            netC->send(sarac::net::encode(sarac::net::RefineryBox{uint8_t(q.refinery), uint8_t(q.place),
                                                                   uint8_t(q.level), uint8_t(q.kind), false}),
                       sarac::net::Delivery::Reliable);
        }
      for (const auto& [r, change] : front.refineryAccountOut)  // 0x5B FUN_004aced0 (OWNERBOR, FUN_004faa50 0x2E)
        if (r >= 0 && r < 256)
          netC->send(sarac::net::encode(sarac::net::RefineryAccount{uint8_t(r), 0, change}), sarac::net::Delivery::Reliable);
      front.refineryAccountOut.clear();
      for (const auto& [r, in] : front.refineryVisits)  // 0x79 FUN_004ad2b0
        if (r >= 0 && r < 256)
          netC->send(sarac::net::encode(sarac::net::RefineryVisit{uint8_t(r), uint8_t(in ? 1 : 0)}), sarac::net::Delivery::Reliable);
      front.refineryVisits.clear();
      for (int r : front.stockRequests)  // 0x4C
        if (r >= 0 && r < 256) {
          sarac::net::RefineryStock q;
          q.refinery = uint8_t(r);
          q.request = true;
          netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
        }
      front.stockRequests.clear();
      for (const auto& [r, v] : front.regulatorsOut)  // 0x5D FUN_004acf00
        if (r >= 0 && r < 256) {
          sarac::net::RefineryRegulators q;
          q.refinery = uint8_t(r);
          for (int i = 0; i < 4; ++i) q.regulators[i] = int16_t(std::clamp(v[size_t(i)], -100, 999));
          netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
        }
      front.regulatorsOut.clear();
      for (const auto& g : front.goodsOut) {  // 0x77 FUN_004ad220 / 0x76 FUN_004ad280
        if (g.refinery < 0 || g.refinery >= 256 || g.op.bay < 0 || g.op.bay >= 256) continue;
        if (g.op.before != netCargoLast || g.op.creditsBefore != netCreditsLast) {  // the cargo the action starts from
          netC->send(sarac::net::encode(sarac::net::toCargo(g.op.creditsBefore, front.player.shipClass, g.op.before)),
                     sarac::net::Delivery::Reliable);
          netCargoLast = g.op.before;
          netCreditsLast = g.op.creditsBefore;
        }
        netC->send(sarac::net::encode(sarac::net::RefineryGoods{uint8_t(g.refinery), uint8_t(g.op.op), uint8_t(g.op.bay),
                                                                uint8_t(g.op.all ? 1 : 0), uint16_t(std::max(g.op.item, 0)),
                                                                int16_t(g.op.field)}),
                   sarac::net::Delivery::Reliable);
        netCargoLast.clear();  // the result follows with the next cargo report
        netCreditsLast = -1;
      }
      front.goodsOut.clear();
      for (const auto& [r, q] : front.queueOut)  // 0x82 FUN_004ad530
        if (r >= 0 && r < 256) {
          sarac::net::RefineryQueue m;
          m.refinery = uint8_t(r);
          for (const auto& o : q) m.orders.push_back({o.itemId, o.count, o.mask});
          netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
        }
      front.queueOut.clear();
      if (world)
        for (const auto& a : world->takeAnimalNet()) {  // 0x12 / 0x14 / 0x95 / 0x13 / 0x35 / 0xBB / 0x37
          using namespace sarac::net;
          const int64_t t = netC->clock().serverTime(now);
          const uint16_t id = uint16_t(std::clamp(a.animal, 0, 65535));
          if (a.kind == 0 || a.kind == 3 || a.kind == 4 || a.kind == 10) {
            AnimalAttack m{uint8_t(a.kind == 10 ? 5 : a.kind), id, me, t - a.ageMs};
            m.pos[0] = wrapWorld(a.pos.x);  // the animal's pose (ask / secondary / started), the collision (end)
            m.pos[1] = int32_t(a.pos.y);
            m.pos[2] = wrapWorld(a.pos.z);
            m.dir[0] = int16_t(a.dir.x);
            m.dir[1] = int16_t(a.dir.y);
            m.dir[2] = int16_t(a.dir.z);
            m.reason = a.kind == 3 && a.value == 1 ? 1 : 0;
            netC->send(encode(m), Delivery::Reliable);
          } else if (a.kind == 5) {
            AnimalKilled k;
            k.animal = id;
            k.station = me;
            k.time = t;
            k.pos[0] = wrapWorld(a.pos.x);
            k.pos[1] = int32_t(a.pos.y);
            k.pos[2] = wrapWorld(a.pos.z);
            auto row = [](const sarac::Vec3& v, int16_t o[3]) {
              o[0] = int16_t(std::lround(v.x * 1024));
              o[1] = int16_t(std::lround(v.y * 1024));
              o[2] = int16_t(std::lround(v.z * 1024));
            };
            row(a.dir, k.dir);
            row(a.up, k.up);
            k.shredded = a.shredded;
            netC->send(encode(k), Delivery::Reliable);
          } else if (a.kind == 6 || a.kind == 7 || a.kind == 9) {  // 0x35 / 0xBB / 0x2C
            netC->send(encode(AnimalEvent{uint8_t(a.kind == 6 ? 0 : a.kind == 9 ? 1 : 2), id, me, uint16_t(std::clamp(a.value, 0, 65535)), t}),
                       Delivery::Reliable);
          } else if (a.kind == 8) {
            netC->send(encode(AnimalSquare{id}), Delivery::Reliable);
          }
        }
        if (sarac::Vec3 at; world->takeTerrainAsk(at)) {  // 0x36
          using namespace sarac::net;
          sarac::net::TerrainCellsRequest r;
          r.pos[0] = wrapWorld(at.x);
          r.pos[1] = int32_t(at.y);
          r.pos[2] = wrapWorld(at.z);
          netC->send(encode(r), Delivery::Reliable);
        }
        for (const auto& e : world->takeEffectNet())  // 0x81 / 0x8A / 0xB0 (the value is the server's)
          netC->send(encode(sarac::net::WeaponEffect{uint8_t(e.kind), me, 0}), sarac::net::Delivery::Reliable);
        for (const auto& l : world->takeLauncherShots()) {  // 0xAE
          sarac::net::LauncherShot o;
          o.station = me;
          o.target = l.target;
          o.type = l.type;
          o.id = l.id;
          o.stealth = l.stealth;
          o.pos = {sarac::net::wrapWorld(l.pos.x), int32_t(l.pos.y), sarac::net::wrapWorld(l.pos.z)};
          for (int k = 0; k < 3; ++k) o.dir[size_t(k)] = int16_t(std::lround((&l.dir.x)[k] * 1024));
          netC->send(encode(o), sarac::net::Delivery::Reliable);
        }
        for (const auto& [inst, gate] : world->takeDockNet())  // 0x21
          netC->send(encode(sarac::net::DockFlight{me, uint16_t(inst), uint8_t(gate)}), sarac::net::Delivery::Reliable);
        for (const auto& p : world->takePoliceNet()) {  // 0x27 / 0x9A, 0x2B, 0x29, 0x2A, 0x39, 0x98
          using namespace sarac::net;
          const uint8_t c = uint8_t(p.city), b = uint8_t(p.boat);
          if (p.kind == 0) {
            netC->send(encode(PoliceRequest{c, uint8_t(p.mask)}), Delivery::Reliable);
          } else if (p.kind == 1) {
            netC->send(encode(PoliceLeave{c, b}), Delivery::Reliable);
          } else if (p.kind <= 3) {
            PoliceBoatState m;
            m.kind = uint8_t(p.kind == 2 ? 1 : 2);
            m.city = c;
            m.boat = b;
            m.state = uint8_t(p.kind == 2 ? 2 : 3);
            m.target = me;
            m.pos[0] = wrapWorld(p.pos.x);
            m.pos[1] = int32_t(p.pos.y);
            m.pos[2] = wrapWorld(p.pos.z);
            m.dir[0] = int16_t(std::lround(p.dir.x * 1024));
            m.dir[1] = int16_t(std::lround(p.dir.y * 1024));
            m.dir[2] = int16_t(std::lround(p.dir.z * 1024));
            m.time = netC->clock().serverTime(now);
            netC->send(encode(m), Delivery::Reliable);
          } else {
            netC->send(encode(PoliceDamage{c, b, uint8_t(std::clamp(p.damage, 0, 255)), p.kind == 5, uint8_t(p.band),
                                           p.mineId}),
                       Delivery::Reliable);
          }
        }
        for (const auto& o : world->takeOutpostNet()) {  // 0x42 / 0x44 / 0x46
          if (o.kind == 2) {
            netC->send(sarac::net::encode(sarac::net::OutpostDamage{uint8_t(o.outpost), uint8_t(o.platform),
                                                                    uint8_t(std::clamp(o.damage, 0, 255)), false, 0}),
                       sarac::net::Delivery::Reliable);
            continue;
          }
          sarac::net::OutpostBox m;
          m.outpost = uint8_t(o.outpost);
          m.platform = uint8_t(o.platform);
          m.city = uint8_t(o.city);
          m.stage = uint8_t(o.kind);
          m.damage = uint8_t(std::clamp(o.damage, 0, 255));
          m.pos = {int32_t(o.pos.x), int32_t(o.pos.y), int32_t(o.pos.z)};
          m.dir = {int16_t(o.dir[0]), int16_t(o.dir[1]), int16_t(o.dir[2])};
          netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
        }
      for (const auto& [r, p] : front.upgradePricesOut)  // 0x83 FUN_004ad600
        if (r >= 0 && r < 256) {
          sarac::net::RefineryUpgradePrices m;
          m.refinery = uint8_t(r);
          for (int i = 0; i < 6; ++i) m.prices[size_t(i)] = std::clamp(p[size_t(i)], 0, sarac::net::kMaxUpgradePrice);
          netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
        }
      front.upgradePricesOut.clear();
      if (world)
        for (const auto& [set, cam] : world->takeCameraNet()) {  // 0x9C / 0x9D
          sarac::net::Camera m;
          m.kind = set ? 0 : 1;
          m.cameras = {sarac::net::toCameraEntry(cam)};
          netC->send(sarac::net::encode(m), sarac::net::Delivery::Reliable);
        }
      for (const auto& [bits, city] : front.licenceOut)  // 0x88 with the city
        netC->send(sarac::net::encode(sarac::net::UpgradeLicence{uint8_t(bits & 0x3F), uint8_t(std::clamp(city, 0, 6))}),
                   sarac::net::Delivery::Reliable);
      front.licenceOut.clear();
      for (const auto& o : front.purchaseOut) {  // the state before the purchase, then the purchase
        if (o.items != netCargoLast || o.ship != netShipLast || o.credits != netCreditsLast || o.shipClass != netClassLast) {
          auto cs = sarac::net::toCargo(o.credits, o.shipClass, o.items, o.ship);
          cs.hitsApplied = netHitsApplied;
          netHitsSent = netHitsApplied;
          netC->send(sarac::net::encode(cs), sarac::net::Delivery::Reliable);
          netCargoLast = o.items;
          netShipLast = o.ship;
          netCreditsLast = o.credits;
          netClassLast = o.shipClass;
        }
        netC->send(sarac::net::encode(sarac::net::Purchase{uint8_t(o.kind), uint8_t(std::clamp(o.city, 0, 6)),
                                                           int16_t(o.slot), o.level, o.x, o.z}),
                   sarac::net::Delivery::Reliable);
      }
      front.purchaseOut.clear();
      for (const auto& [amount, name] : front.transferOut)  // 0x25 kind 1 FUN_004ac6e0
        netC->send(sarac::net::encode(sarac::net::MoneyTransfer{0, amount, name.substr(0, 32)}),
                   sarac::net::Delivery::Reliable);
      front.transferOut.clear();
      for (const auto& [r, city] : front.transportCalls)  // 0x6D FUN_004ad1a0
        if (r >= 0 && r < 256 && city >= 1 && city <= 4)
          netC->send(sarac::net::encode(sarac::net::TransportReport{0, 0, uint8_t(r), uint8_t(city), 0, 0}),
                     sarac::net::Delivery::Reliable);
      front.transportCalls.clear();
      for (const auto& a : front.refineryActions)  // 0x80 FUN_004ad4e0 / 0x7D FUN_004ad4b0
        if (a.refinery >= 0 && a.refinery < 256)
          netC->send(sarac::net::encode(sarac::net::RefineryOwnerAction{uint8_t(a.refinery), uint8_t(a.action),
                                                                         uint8_t(a.value ? 1 : 0)}),
                     sarac::net::Delivery::Reliable);
      front.refineryActions.clear();
      for (int r : front.mailboxRequests)  // 0x62 FUN_004ad0b0
        if (r >= 0 && r < 256) {
          sarac::net::RefineryMailbox q;
          q.refinery = uint8_t(r);
          q.request = true;
          netC->send(sarac::net::encode(q), sarac::net::Delivery::Reliable);
        }
      front.mailboxRequests.clear();
      for (const auto& [r, text] : front.mailboxPosts)  // 0x61 FUN_004ad060
        if (r >= 0 && r < 256)
          netC->send(sarac::net::encode(sarac::net::RefineryPost{uint8_t(r), text.substr(0, 255)}), sarac::net::Delivery::Reliable);
      front.mailboxPosts.clear();
      for (const auto& rep : front.mailboxReports)  // 0x97 FUN_004adb20 + 0x96 FUN_004adac0
        if (rep.refinery >= 0 && rep.refinery < 256)
          netC->send(sarac::net::encode(sarac::net::RefineryReport{uint8_t(rep.refinery), rep.subject.substr(0, 64), rep.times}),
                     sarac::net::Delivery::Reliable);
      front.mailboxReports.clear();
      for (const auto& e : netScoreEvents) netC->send(sarac::net::encode(e), sarac::net::Delivery::Reliable);
      netScoreEvents.clear();
      for (uint32_t h : front.salaryRequests)  // original 0x92 FUN_004ad900 (Salary_Pay FUN_004c4590)
        if (h > 0) netC->send(sarac::net::encode(sarac::net::SalaryRequest{h}), sarac::net::Delivery::Reliable);
    }
    front.cityTrades.clear();
    front.salaryRequests.clear();
    front.online = netC->state() == Client::State::Online;
    if (world && world->netRefineries() != front.online) world->setNetRefineries(front.online);
    if (world && world->netDepth() != front.online) world->setNetDepth(front.online);
    if (front.online && !sarac::pointsSink())
      sarac::pointsSink() = [&netScoreEvents](int e, int i, bool x) {  // FUN_004ad8c0 (0x90) instead of the own sum
        netScoreEvents.push_back(sarac::net::ScoreEvent{uint8_t(e), x, uint16_t(std::clamp(i, 0, 0xFFFF))});
      };
    else if (!front.online && sarac::pointsSink())
      sarac::pointsSink() = nullptr;
    if (netC->state() == Client::State::Online && netCargoReady && now - netCargoSentMs >= 250) {
      // own changes go to the server (original Net_SendCargoSpace FUN_004ac4d0 at the city / exit points)
      sarac::inv::Items items = sarac::inv::itemsOf(front.player);
      sarac::inv::Ship ship = sarac::inv::shipOf(front.player);
      if (items != netCargoLast || ship != netShipLast || front.player.credits != netCreditsLast ||
          front.player.shipClass != netClassLast || netHitsApplied != netHitsSent) {
        if (world) for (const auto& k : world->takePickups())
          netC->send(sarac::net::encode(sarac::net::Pickup{k.key, int16_t(k.item)}), sarac::net::Delivery::Reliable);
        auto cs = sarac::net::toCargo(front.player.credits, front.player.shipClass, items, ship);
        cs.hitsApplied = netHitsApplied;
        netHitsSent = netHitsApplied;
        netC->send(sarac::net::encode(cs), sarac::net::Delivery::Reliable);
        netCargoLast = std::move(items);
        netShipLast = std::move(ship);
        netCreditsLast = front.player.credits;
        netClassLast = front.player.shipClass;
        netCargoSentMs = now;
      }
    }
    if (netC->state() != Client::State::Online || !atSea) {
      netC->clearOwnState();
      netHasLast = false;
      if (world) {
        world->setRemoteSubs({});
        world->clearRemoteWeapons();  // only cleared: no owner left the game (0x01)
        world->takeWeaponsGone();
        world->setNetMines(netC->state() == Client::State::Online);
        // online the radio stays with the server off the sea as well: the radio screen and the agents' room of a city
        // (A54) send their lines with the next frame (0x08 FUN_004ac240)
        if (netC->state() != Client::State::Online) {
          world->setNetChat(false);
          world->takeRadioOut();
        }
        if (netC->state() != Client::State::Online) world->clearServerMines();
        world->takeMinesLaid();
        world->takeMineIgnite();
        world->takeDockMessages();
        world->takeTowMessages();
        if (netC->state() != Client::State::Online) world->takePickups();
        world->takeTransportReports();
      }
      netTransportsAsked = false;
      return;
    }
    RemoteReport own = world->ownReport();
    // a jump (teleporter, dock exit, respawn) is reported as such; the server accepts it without the speed check (A208)
    const Vec3 d = own.pos - netLastPos;
    if (netPlaced ||
        (netHasLast && std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > 5000.0f * float(now - netLastMs) / 1000.0f + 2000.0f))
      own.teleported = true;
    netPlaced = false;
    netLastPos = own.pos;
    netLastMs = now;
    netHasLast = true;
    {
      sarac::net::SubState ss = sarac::net::toSubState(own);
      const int64_t t = netC->clock().serverTime(now);
      for (const auto& e : world->policeEscorts()) {  // stepInfo 0x40 (FUN_00470ba0)
        sarac::net::PoliceEscort pe;
        pe.city = uint8_t(e.city);
        pe.boat = uint8_t(e.boat);
        pe.pos[0] = sarac::net::wrapWorld(e.pos.x);
        pe.pos[1] = int32_t(e.pos.y);
        pe.pos[2] = sarac::net::wrapWorld(e.pos.z);
        pe.dir[0] = int16_t(std::lround(e.dir.x * 1024));
        pe.dir[1] = int16_t(std::lround(e.dir.y * 1024));
        pe.dir[2] = int16_t(std::lround(e.dir.z * 1024));
        pe.time = t;
        ss.escorts.push_back(pe);
      }
      netC->setOwnState(ss);
    }
    if (auto c = netC->takeCorrection())  // the server has the last word: back to the last accepted state
      world->setSubWorldPose(float(c->pos[0]), float(c->pos[1]), float(c->pos[2]), sarac::net::unpackAngle(c->yaw));
    netC->pruneOthers(now);
    const int64_t netNow = netC->clock().serverTime(now);
    for (const auto& [st, o] : netC->others()) remotes.report(sarac::net::toReport(st, o.state), netNow);
    // FUN_00526660: each 20 ms step corrected by the ground / ceiling where the previous one left the proxy (A209)
    for (const World::ProxyLift& l : world->takeProxyLifts()) remotes.lift(l.station, float(l.dy));  // A223
    remotes.update(netNow, RemoteSubs::kDropMs, [&](const sarac::RemoteReport& r, const sarac::Vec3& p) {
      return world->remoteGroundStep(r.shipClass, r.yaw, r.pitch, r.roll, p);
    });
    std::vector<RemoteSubs::View> views = remotes.views();
    for (auto& v : views) {
      v.pos = sarac::net::nearestImage(v.pos, own.pos);
      if (auto p = netC->peers().find(v.station); p != netC->peers().end())
        sarac::setProxyInfo(v, p->second.name, p->second.city, p->second.rank, p->second.cityFlags,
                            p->second.beaconFlags);
    }
    world->setRemoteSubs(views);
    world->setOwnStation(netC->welcome().station);
    std::vector<World::RemoteWeapons> weapons;  // stepInfo copies of the stations still reporting
    for (const auto& [st, o] : netC->others()) {
      World::RemoteWeapons w{st, o.state.netTime, int(std::clamp<int64_t>(netNow - o.state.netTime, 0, 3000)), {}};
      for (const auto& e : o.state.weapons) {
        WeaponStep step = sarac::net::toStep(e);
        step.pos = sarac::net::nearestImage(step.pos, own.pos);
        w.steps.push_back(step);
      }
      w.kingpin = sarac::net::toReport(st, o.state).kingpin;  // entry 0xFF: hangs at the owner, no position
      weapons.push_back(std::move(w));
      for (const auto& e : o.state.escorts) {  // stepInfo 0x40 -> FUN_00470b50
        const sarac::Vec3 p = sarac::net::nearestImage({float(e.pos[0]), float(e.pos[1]), float(e.pos[2])}, own.pos);
        world->policeEscort(st, e.city, e.boat, p, {e.dir[0] / 1024.0f, e.dir[1] / 1024.0f, e.dir[2] / 1024.0f},
                            int(std::clamp<int64_t>(netNow - e.time, 0, 600000)));
      }
    }
    world->syncRemoteWeapons(weapons);
    // A215: 0x01 for a station that left the game (PlayerInfo without a name): its copies end, the torpedo
    // copies with their explosion (FUN_004a33c0); a station only out of sight keeps its copies flying
    std::vector<uint16_t> left;
    for (const auto& c : world->weaponCopies())
      if (!netC->peers().count(c.station) && std::find(left.begin(), left.end(), c.station) == left.end())
        left.push_back(c.station);
    for (uint16_t st : left) world->ownerLeft(st);
  };
  bool running = true;
  while (running) {
    SDL_Event ev;
    pollJoystick();
    front.joyRaw = joyRaw;
    front.calibFrame();
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_EVENT_QUIT) running = false;
      // FUN_00464880: every typed character goes to the cheat words - at sea and in every dialog (FUN_0048f2b0 /
      // FUN_0048f560 / FUN_00434760); the handler FUN_00473800 works on the player object of the game
      if (ev.type == SDL_EVENT_KEY_DOWN && world && !viewer && !composedChars)
        if (const char ch = cheatChar(ev.key.key, ev.key.mod))
          for (int id : cheats.feed(ch, uint32_t(SDL_GetTicks()))) world->cheat(id);
      if (ev.type == SDL_EVENT_TEXT_INPUT && world && !viewer && composedChars)  // Windows-1252 like WM_CHAR (ANSI)
        for (const char ch : sarac::utf8ToLatin(ev.text.text))
          if (ch) for (int id : cheats.feed(ch, uint32_t(SDL_GetTicks()))) world->cheat(id);
      if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_F && front.state() != FrontEnd::State::World) {
        SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
        continue;
      }
      if (viewer) {
        if (ev.type == SDL_EVENT_KEY_DOWN) {
          const size_t n = images.size();
          switch (ev.key.key) {
            case SDLK_ESCAPE: running = false; break;
            case SDLK_RIGHT: showAsset(cur + 1); break;
            case SDLK_LEFT: showAsset(cur + n - 1); break;
            case SDLK_PAGEDOWN: showAsset(cur + 50); break;
            case SDLK_PAGEUP: showAsset(cur + n - 50 % n); break;
            case SDLK_HOME: showAsset(0); break;
            default: break;
          }
        }
        continue;
      }
      if (front.state() == FrontEnd::State::World) {
        if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE && world && world->view() == World::View::Photo) {
          world->setView(World::View::Cockpit);  // leave the camera view
          continue;
        }
        // a question in the message window (kind 4, FUN_00518d50) is answered by Y / N / Esc (FUN_0043ab60)
        auto answerQuestion = [&](bool yes) {
          const int r = world->answerSellQuestion(yes);
          worldMsg.clear();  // FUN_0043ab20: the window is emptied
          if (r >= 0) {
            front.sellRefinery(r, cityPrice(world->refineries().refineries[size_t(r)], front.catalog()));
            front.save();
          }
          showWorldMsg();
        };
        if (front.helpOpen() && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP)) {
          // FUN_004cc140 event 0x16: Return (0xD) / F12 (-0x58) end the help; in the sea mode 0x80000002 a view command
          // (FUN_004567b0, table 0x5b5080) ends it too and runs afterwards (DAT_00643cd4, FUN_0047ae10); any other key
          // does nothing. Esc (character 0x1B) asks the handler with event 0x14 (FUN_00434760 0x434970), which answers 1:
          // the dialog ends without running "Exit"
          if (ev.type == SDL_EVENT_KEY_UP || ev.key.repeat) continue;
          const int hc = front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod));
          if (ev.key.key == SDLK_ESCAPE || ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER ||
              ev.key.scancode == SDL_SCANCODE_F12) {
            front.closeHelp();
            continue;
          }
          if (seaDialogCommand(hc) != SeaDialogCmd::Now) continue;
          front.closeHelp();  // the view command runs below
        }
        if (keyHelp.open && ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {  // FUN_00531580 with DAT_005dbd40 & 0x4000000
          const int hk = dikCode(ev.key.scancode);
          if (hk == 1) { keyHelp.open = false; continue; }  // Esc: closed, the event is taken (FUN_0045b3c0)
          // PgDn / PgUp (key down) turn the page (FUN_00462489); the key then still goes to the commands, and a command
          // that runs closes the screen (FUN_0048f2b0 != 0) - with the default keys "Rolle rechts" / "Steigen" (A175)
          if (hk == 0x51 && keyHelp.hasNext()) keyHelp.draw(keyHelpFb, hudUi, front.keymap, front.catalog(), 2);
          else if (hk == 0x49 && keyHelp.hasPrev()) keyHelp.draw(keyHelpFb, hudUi, front.keymap, front.catalog(), 1);
        }
        // radio input (FUN_0041cef0 as character callback DAT_0063dc10): characters, backspace, Return sends, Esc
        // cancels; key events pass the filter FUN_0041cec0 (Radio::keyTaken): only the character keys of the main
        // block and Esc are taken, the others (and every release) still reach the game
        if (world && world->radioTyping() && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP ||
                                              ev.type == SDL_EVENT_TEXT_INPUT)) {
          if (ev.type == SDL_EVENT_TEXT_INPUT) {
            world->radioText(sarac::utf8ToLatin(ev.text.text));
            continue;
          }
          bool taken = Radio::keyTaken(dikCode(ev.key.scancode), ev.type == SDL_EVENT_KEY_DOWN);
          if (ev.type == SDL_EVENT_KEY_DOWN) {
            if (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER) world->radioKey(0x0D), taken = true;
            else if (ev.key.key == SDLK_BACKSPACE) world->radioKey(8);
            else if (ev.key.key == SDLK_ESCAPE) world->radioKey(0x1B);
          }
          if (taken) continue;
        }
        // command 71 "Exit (Ruhemodus-Bildschirm)" (FUN_0045fe20), Esc by default, from the key table
        const bool exitCmd = ev.type == SDL_EVENT_KEY_DOWN &&
                             front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod)) == kCmdExit;
        if (exitCmd && world && world->privateChat().cockpitQuestion()) {  // callback 0x41e910 with Esc: no
          world->privateChat().answer(false);
          worldMsg.clear();
          continue;
        }
        if (exitCmd && world && world->sellQuestionOpen()) {
          answerQuestion(false);  // FUN_0045fe20: question open -> FUN_0043ab60(0x1B) -> callback(4)
          continue;
        }
        if (exitCmd) {
          // key 71 FUN_0045fe20 -> DAT_00635188 -> FUN_00531580: dormant screen (mode 0x802) unless destroyed (+0x190),
          // also while the dormant mode runs (DAT_00643be4 != 3)
          if (world && world->destroyed()) continue;
          if (world) world->stopSounds();
          if (world) {
            FrontEnd::NavInfo n;
            n.dormant = true;
            n.tooDeep = world->tooDeepForDormant();
            n.playerX = world->subPos().x;
            n.playerZ = world->subPos().z;
            n.cameras = front.player.cameras;
            n.ground = [&](float x, float z) { return world->groundHeight(x, z); };
            front.openNavigation(n);
          } else {
            front.jumpTo(FrontEnd::State::MainMenu);
          }
          continue;
        }
        if ((ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && world && !ev.key.repeat) {
          const bool down = ev.type == SDL_EVENT_KEY_DOWN;
          const SDL_Keycode k = ev.key.key;
          // key commands (Key_set.cpp, FUN_004565c0): DIK code + Shift/Ctrl/Alt -> command of the table; a held
          // command is released with its key even when the modifiers changed meanwhile
          const int dik = dikCode(ev.key.scancode);
          const int mods = keyMods(ev.key.mod);
          int cmd = -1;
          static std::map<int, int> heldCmd;
          if (down) {
            cmd = front.keymap.dispatch(dik, mods);
            if (cmd >= 0) heldCmd[dik] = cmd;
          } else if (auto it = heldCmd.find(dik); it != heldCmd.end()) {
            cmd = it->second;
            heldCmd.erase(it);
          }
          const World::View view = world->view();
          const bool special = view == World::View::Photo || view == World::View::Seraphim;
          if (view == World::View::Photo) {  // remote camera view (mode 0xC, FUN_00531580): turn / tilt / reset
            switch (k) {
              // every key-down event (also the system repeat) turns the view (FUN_00531580 key queue)
              case SDLK_KP_4: case SDLK_LEFT: if (down) world->photoKey(World::PhotoLeft); break;
              case SDLK_KP_6: case SDLK_RIGHT: if (down) world->photoKey(World::PhotoRight); break;
              case SDLK_KP_8: case SDLK_UP: if (down) world->photoKey(World::PhotoUp); break;
              case SDLK_KP_2: case SDLK_DOWN: if (down) world->photoKey(World::PhotoDown); break;
              case SDLK_KP_5: if (down) world->resetPhotoView(); break;  // FUN_004b3e60, DAT_00642a68 = 0
              default: if (down) world->photoKeyOther(); break;
            }
          } else if (view == World::View::Seraphim) {  // F11 free camera (own keys)
            switch (k) {
              case SDLK_W: world->setKey(World::Forward, down); break;
              case SDLK_S: world->setKey(World::Back, down); break;
              case SDLK_A: world->setKey(World::Left, down); break;
              case SDLK_D: world->setKey(World::Right, down); break;
              case SDLK_R: world->setKey(World::Up, down); break;
              case SDLK_F: world->setKey(World::Down, down); break;
              case SDLK_UP: world->setKey(World::PitchUp, down); break;
              case SDLK_DOWN: world->setKey(World::PitchDown, down); break;
              case SDLK_LSHIFT: case SDLK_RSHIFT: world->setKey(World::Fast, down); break;
              default: break;
            }
          }
          // age of the key event (FUN_0048f2b0 passes clock - event time to the press call)
          const int ageMs = int((SDL_GetTicksNS() - ev.key.timestamp) / 1000000);
          auto act = [&](SubAction a) { world->subAction(a, down, ageMs); };
          auto tap = [&](SubAction a) { world->subAction(a, true); world->subAction(a, false); };
          auto openMap = [&](bool camera) {
            world->stopSounds();
            FrontEnd::NavInfo n;
            n.camera = camera;
            n.newCamera = camera;
            n.playerX = world->subPos().x;
            n.playerZ = world->subPos().z;
            if (!camera) {
              n.navSet = n.worldNavSet = world->hasNavPoint();
              n.navX = n.worldNavX = world->navX();
              n.navZ = n.worldNavZ = world->navZ();
              n.height = n.worldHeight = world->navHeight();
            }
            // AUTOPILO (FUN_004d97d0 / FUN_004d8e80): player y, sea level, autopilot +0x30C / phase +0x310, forward row,
            // speed +0x154, FUN_004bc370(+0x230 / +0x15C), silent running +0x270, city rectangles DAT_00639700
            const Submarine& s = world->sub();
            n.playerY = world->subPos().y;
            n.sea = world->seaLevel();
            n.autopilotOn = world->autopilotOn();
            n.apPhase = s.apPhase;
            n.fwdX = s.fwdRow()[0];
            n.fwdZ = s.fwdRow()[2];
            n.moving = int(s.speed) != 0;
            n.throttle = s.throttlePercent();
            n.vFull = int(s.throttleSpeed(100));
            n.vThrottle = int(s.throttleSpeed(s.throttlePercent()));
            n.silent = s.silentRunning;
            for (int i = 0; i < world->cityCount(); ++i) {
              const City& c = world->city(i);
              const float cs = world->cellToWorldX(1.0f) - world->cellToWorldX(0.0f);
              n.cityRects.push_back({int(world->cellToWorldX(float(c.cellX))), int(world->cellToWorldZ(float(c.cellZ))),
                                     int(float(c.cellDX) * cs), int(float(c.cellDZ) * cs), c.name});
            }
            n.cameras = front.player.cameras;
            n.ground = [&](float x, float z) { return world->groundHeight(x, z); };
            n.tooDeep = world->tooDeepForDormant();
            front.openNavigation(n);
          };
          auto msg = [&](const std::string& m) { if (!m.empty()) showMsg(m, 3000, false); };
          bool handled = cmd >= 0;
          if (cmd >= 0 && cmd <= kCmdSink) {  // held drive commands (FUN_004600c0 ...)
            static const SubAction kDrive[] = {SubAction::ThrottleUp, SubAction::ThrottleDown, SubAction::Reverse,
                                               SubAction::YawLeft, SubAction::YawRight, SubAction::NoseUp,
                                               SubAction::NoseDown, SubAction::RollRight, SubAction::RollLeft,
                                               SubAction::Climb, SubAction::Sink};
            if (!special || !down) act(kDrive[cmd]);
          } else if (cmd >= kCmdCamCw && cmd <= kCmdCamDown) {  // FUN_0045fb70..FUN_0045fc60: orbit camera (F4 view)
            world->setOrbitKey(cmd - kCmdCamCw, down && view == World::View::External);
          } else if (cmd == kCmdRowUp || cmd == kCmdRowDown) {  // FUN_00460580 / FUN_004605c0 (held)
            world->setHarvestHeld(cmd == kCmdRowUp ? -1 : 1, down);
          } else if (cmd >= kCmdBeamLeft && cmd <= kCmdBeamFwd) {  // FUN_004604c0..FUN_00460550 (held)
            world->setBeamMoveHeld(cmd - kCmdBeamLeft, down);
          } else if (cmd >= 0 && down) {
            switch (cmd) {
              case kCmdNoBubbles: if (!special) tap(SubAction::Level); break;  // FUN_00460010 -> FUN_004bde40
              case kCmdEngine: if (!special) world->engineKey(); break;  // FUN_00460110 -> FUN_004be330
              case kCmdSilent: if (!special) world->silentKey(); break;  // FUN_00460160
              case kCmdQuickStop: if (!special) tap(SubAction::Stop); break;  // FUN_00460130 -> FUN_004be4b0
              case kCmdLights: if (view != World::View::Seraphim) world->cycleLights(); break;  // FUN_00460150
              case kCmdJammer: world->toggleJammer(); break;  // FUN_0045fdc0
              case kCmdYes: case kCmdNo:  // FUN_0045fe60 / FUN_0045fe90: only with a question in the window
                if (world->privateChat().cockpitQuestion()) {  // FUN_0043a880 kind 4 -> callback FUN_0041e910
                  world->privateChat().answer(cmd == kCmdYes);
                  worldMsg.clear();
                } else if (world->sellQuestionOpen()) answerQuestion(cmd == kCmdYes);
                break;
              case kCmdViewCabin: world->setView(World::View::Cockpit); break;
              case kCmdViewOutside: world->setView(World::View::External); break;
              case kCmdLookFront: world->setView(World::View::Forward); break;
              case kCmdLookPort: world->setView(World::View::Port); break;            // FUN_0045fb10 -> 5
              case kCmdLookAft: world->setView(World::View::Aft); break;              // FUN_0045fb30 -> 6
              case kCmdLookStarboard: world->setView(World::View::Starboard); break;  // FUN_0045fb20 -> 7
              case kCmdLookUp: world->setView(World::View::Up); break;                // FUN_0045fb40 -> 8
              case kCmdLookDown: world->setView(World::View::Down); break;            // FUN_0045fb50 -> 9
              case kCmdSeraphim: world->setView(World::View::Seraphim); break;
              case kCmdSonarRange: world->cycleSonarRange(); break;      // FUN_004602e0
              case kCmdMiniSonar: world->toggleMiniSonar(); break;       // FUN_004602b0
              case kCmdSonarView: world->cycleSonarView(); break;        // FUN_00460290 -> FUN_004bef00
              case kCmdChat: world->radioEnter(); break;          // FUN_0045fd10 (Enter, Socrates mode 3)
              case kCmdRadioScroll: world->radioCycle(); break;   // FUN_0045fda0 (Shift+R, Socrates mode 3)
              case kCmdRadioMain: world->radioMainChannel(); break;  // FUN_0045fd70 (R, Socrates mode 3, no combat)
              case kCmdCockpitNext: world->cycleCockpitMode(1); break;   // FUN_00460300
              case kCmdCockpitPrev: world->cycleCockpitMode(-1); break;  // FUN_00460310
              case kCmdDocking: if (view != World::View::Seraphim) world->toggleDockingDevice(); break;  // FUN_00460270
              case kCmdTow: world->toggleWinch(); break;  // FUN_004604a0 (K): winch mode
              case kCmdBeam: world->toggleBeam(); if (int mx, my; world->takeMouseWarp(mx, my)) { float wx = 0, wy = 0; if (SDL_RenderCoordinatesToWindow(ren, float(mx), float(my), &wx, &wy)) SDL_WarpMouseInWindow(win, wx, wy); } break;                 // FUN_00460440
              case kCmdHarvestAll: msg(world->harvest(true)); break;     // FUN_00460460
              case kCmdCapsule: world->releaseCapsule(); break;          // FUN_00460280
              case kCmdAutopilot: world->toggleAutopilot(); break;       // FUN_00460470 -> FUN_004c3f90
              case kCmdSlot1: case kCmdSlot2: case kCmdSlot3: case kCmdSlot4:  // FUN_0045fc90..
                msg(world->weaponKey(cmd - kCmdSlot1 + 1));
                break;
              case kCmdSlotNext: world->weaponKey(0); break;             // FUN_0045fcd0
              case kCmdFire: msg(world->fireKey()); break;               // FUN_00460180
              case kCmdEmitter: world->emitterKey(); break;               // FUN_00460220
              case kCmdDebugStats: statsLine = !statsLine; break;          // FUN_00460a00 (no debug flag)
              case kCmdDebugCtrlAltF2: world->toggleMoverCones(); break;     // FUN_00460920 (no debug flag)
              case kCmdDebugCtrlAltF3: Terrain::quartering = !Terrain::quartering; break;  // FUN_004608d0
              // group 9 with the debug flag DAT_006036f8 +0x530 (cheat word, docs/gameplay/17_input.md)
              case kCmdDebugCtrlF12: world->debugToggleBoxes(); break;      // FUN_004608a0: DAT_0064ea7c
              case kCmdDebugCtrlTab: world->debugNextStartPlace(); break;   // FUN_00460a20
              case kCmdDebugAltR: world->debugNextOutpost(); break;         // FUN_00460a40
              case kCmdDebugCtrlP: world->debugNextRefinery(); break;       // FUN_00460a60
              case kCmdDebugCtrlE: world->debugStop(); break;               // FUN_00460a80
              case kCmdDebugCtrlT:  // FUN_00460aa0: mode 0x22 (the teleport screen) anywhere; not in the combat modes
                if (world->debugFlag()) {
                  teleOld = fb.px;  // FUN_005300a0
                  world->stopSounds();
                  FrontEnd::NavInfo n;
                  n.teleport = true;
                  n.playerX = world->subPos().x;
                  n.playerY = world->subPos().y;
                  n.playerZ = world->subPos().z;
                  n.sea = world->seaLevel();
                  n.ground = [&](float x, float z) { return world->groundHeight(x, z); };
                  n.cameras = front.player.cameras;
                  n.height = 10;
                  front.openNavigation(n);
                }
                break;
              case kCmdDebugCtrlB: case kCmdDebugAltB:
                // FUN_00460b10 / FUN_00460bc0: not in the capsule (+0x388); FUN_004aeb50(1, +0x3C1 home city, else
                // +0x3CE, else 1), mode 0x202 (FUN_00477430 -> warehouse FUN_004f1320) / 0x402 (FUN_00477610 ->
                // dry dock FUN_004f4e30) - without an outpost (+0x3CD) both open directly; the dry dock keeps its
                // repair / upgrade switches (DAT_005d3dac / DAT_005d3db0)
                if (world->debugFlag() && !front.player.capsule) {
                  const int sel = front.homeCity > 0 ? front.homeCity : front.player.lastHome > 0 ? front.player.lastHome : 1;
                  world->stopSounds();
                  front.enterOutpost(-1, cmd == kCmdDebugCtrlB ? 1 : 0, sel);
                }
                break;
              case kCmdDebugShiftJ: break;  // FUN_00460b80: mode 0x4002 -> FUN_004ed820, trade with another player
              case kCmdDebugAltM:  // FUN_00460ad0: mode 0x2002 -> FUN_00478720: GMONEY.DLG at sea
                if (world->debugFlag() && !front.player.capsule) {
                  world->stopSounds();
                  front.openMoneyAtSea();
                }
                break;
              case kCmdDebugCtrlL: break;  // FUN_004609a0: only in the AOL mode (DAT_00639768), mode 0x20002
              case kCmdScreenshot: {  // FUN_004609e0: "SLIDE%03i.bmp" (EXE 0x5b6118 + 0x5c2df0), counter from 0
                char name[32];
                std::snprintf(name, sizeof name, "SLIDE%03i.bmp", slideNo++);
                // **assumption** (A174): next to the player directory instead of the current directory of the game
                writeBmp((front.saveDir.parent_path() / name).string(), fb.px);
                break;
              }
              case kCmdDetonate: world->manualDetonate(); break;         // FUN_00460240 -> FUN_005332e0
              case kCmdNextTarget: world->skipTarget(); break;           // FUN_00460250
              case kCmdCategoryPrev: case kCmdCategoryNext:              // FUN_00460600 / FUN_00460620
                if (world->cockpitMode() == 5) world->harvestGroupStep(cmd == kCmdCategoryPrev ? -1 : 1);
                break;
              case kCmdMapScreen: if (view != World::View::Seraphim) openMap(false); break;    // FUN_00460390
              case kCmdCameraScreen: if (view != World::View::Seraphim) openMap(true); break;  // FUN_00460410
              case kCmdShrink: case kCmdEnlarge:  // FUN_0045fa40 / FUN_0045fa70: screen size (only at 640x480)
                if (front.graphics.resolution == 1)
                  front.graphics.size = std::clamp(front.graphics.size + (cmd == kCmdShrink ? -1 : 1), 1, 5);
                break;
              case kCmdGroundTex: front.graphics.ground = !front.graphics.ground; break;    // FUN_00460780
              case kCmdObjectTex: front.graphics.objects = !front.graphics.objects; break;  // FUN_004607a0
              case kCmdVisualFx: front.graphics.visual = !front.graphics.visual; break;     // FUN_004607f0
              case kCmdLightFx: front.graphics.lights = !front.graphics.lights; break;      // FUN_004607c0
              case kCmdExplosions: front.graphics.explosions = !front.graphics.explosions; break;  // FUN_00460840
              case kCmdMapping: break;                                                       // FUN_00460860: ret
              case kCmdLowRes: front.lowerResolution(); break;                               // FUN_00460870
              case kCmdDetail: front.toggleDetail(); front.saveOptions(); break;             // FUN_004606b0 (+ FUN_004274b0)
              case kCmdMusicDown: case kCmdMusicUp: case kCmdSoundDown: case kCmdSoundUp: {  // FUN_0045faa0..
                const int ch = (cmd == kCmdMusicDown || cmd == kCmdMusicUp) ? 1 : 0;
                const int d = (cmd == kCmdMusicUp || cmd == kCmdSoundUp) ? 1 : -1;
                front.audio.level[ch] = std::clamp(front.audio.level[ch] + d, 0, 16);
                front.applyAudioSettings();
                break;
              }
              case kCmdRefineryScreen:  // FUN_00460350: refineries loaded, no capsule, an own refinery (FUN_005195d0)
                if (!front.player.capsule && !world->destroyed()) {
                  std::vector<int> own;
                  const auto& rs = world->refineries().refineries;
                  for (size_t r = 0; r < rs.size(); ++r)
                    if (rs[r].state == 1) own.push_back(int(r));
                  // FUN_004776d0 opens the hub only with a valid price table (A245): without it the
                  // mode waits (refineryKeyWait, opened by the sea frame as soon as the table is valid)
                  if (!own.empty() && pricesReady()) {
                    world->stopSounds();
                    front.openRefineryRemote(own);
                  } else if (!own.empty()) {
                    world->stopSounds();  // the sea frame stops (A245): no sound poll FUN_00459830
                    refineryKeyWait = true;
                  }
                }
                break;
              case kCmdRadioScreen: {  // FUN_0045fd40: not in the capsule; DAT_005dbd40 |= 0x10 -> FUN_004795e0
                if (front.player.capsule || world->destroyed()) break;
                world->stopSounds();
                world->radioMut().cancel();  // the cockpit input ends with the screen (FUN_0041fb20)
                FrontEnd::RadioLink l;
                fillRadioLink(l);
                front.openRadioScreen(l);
                break;
              }
              case kCmdCargoScreen:  // FUN_00460320: no capsule (+0x388), sea mode -> FUN_004785b0
                if (!front.player.capsule && !world->destroyed()) {
                  world->stopSounds();
                  front.openCargoAtSea();
                }
                break;
              case kCmdOptionsScreen:  // FUN_004603c0 (sea mode) -> FUN_00479fe0; destroyed: closes at once (FUN_004d0b10)
                if (!world->destroyed()) {
                  world->stopSounds();
                  front.openOptionsAtSea();
                }
                break;
              case kCmdHelp:  // FUN_0047a500 from the sea: topic by the situation, nothing without one
                if (world) {
                  helpFrame = fb.px;
                  front.openHelp(world->helpTopic(), helpFrame);
                }
                break;
              case kCmdMainCommands:  // FUN_00460640: open (only from the sea view) / close
                if (keyHelp.open) keyHelp.open = false;
                else keyHelp.draw(keyHelpFb, hudUi, front.keymap, front.catalog(), 0);
                break;
              default: handled = false; break;  // not implemented (other look directions, debug)
            }
          }
          // FUN_0048f2b0 ran a handler (key down: every bound command; FUN_0048edd0 returns 1) -> DAT_005dbd40 &
          // ~0x4000000, FUN_00471210; with the default keys also PgDn / PgUp right after turning the page (A175)
          if (keyHelp.open && down && cmd >= 0 && cmd != kCmdMainCommands) keyHelp.open = false;
          if (!handled && !special) {
            // own laptop alternatives for keys without a command (no numpad on most Macs) **own addition** A141
            switch (k) {
              case SDLK_EQUALS: act(SubAction::ThrottleUp); break;
              case SDLK_MINUS: act(SubAction::ThrottleDown); break;
              case SDLK_A: case SDLK_BACKSPACE: act(SubAction::Stop); break;
              case SDLK_COMMA: act(SubAction::RollLeft); break;
              case SDLK_PERIOD: act(SubAction::RollRight); break;
              default: break;
            }
          }
        }
        if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_TEXT_INPUT) continue;
      }
      int lx, ly;
      switch (ev.type) {
        case SDL_EVENT_MOUSE_MOTION:
          if (toLogical(ren, ev.motion.x, ev.motion.y, lx, ly)) {
            front.mouseMove(lx, ly);
            if (world && front.state() == FrontEnd::State::World && !front.helpOpen()) world->setMouse(lx, ly);  // beam point
          }
          break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
          if (ev.button.button == SDL_BUTTON_LEFT && toLogical(ren, ev.button.x, ev.button.y, lx, ly)) {
            const bool sea = front.state() == FrontEnd::State::World && world && !front.helpOpen() && !keyHelp.open;
            if (!(sea && world->cockpitClick(lx, ly))) {
              if (sea) world->beamClick();  // event type 1 (FUN_00536850)
              if (ev.button.clicks == 2) front.doubleClick(lx, ly);  // WM_LBUTTONDBLCLK -> event 8
              else front.pressAt(lx, ly, (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            }
          }
          else if (ev.button.button == SDL_BUTTON_RIGHT)
            front.rightClick();
          break;
        case SDL_EVENT_MOUSE_BUTTON_UP:  // drag and drop in the cargo space (event 0x2D)
          if (ev.button.button == SDL_BUTTON_LEFT && toLogical(ren, ev.button.x, ev.button.y, lx, ly)) front.release(lx, ly);
          break;
        case SDL_EVENT_KEY_DOWN:
          if (front.capturingKey()) {  // KEY_SET: the next key becomes the binding (taken on its release)
            front.captureKey(dikCode(ev.key.scancode), keyMods(ev.key.mod));
            break;
          }
          if (isJoyScancode(ev.key.scancode)) break;  // joystick buttons: no character for the dialogs
          if (front.calibrating()) {  // the calibration has the frame handler: every key goes there (also F11 / F12)
            if (!ev.key.repeat) front.key(int(ev.key.key));
            break;
          }
          if (ev.key.scancode == SDL_SCANCODE_F11 && !ev.key.repeat && front.state() != FrontEnd::State::World) {
            front.describeKey();  // F11 in the cargo / shop / dry dock / refinery screens (event 0x16, key -0x57)
            break;
          }
          if (front.state() == FrontEnd::State::RadioScreen && !front.radioInCity() && !ev.key.repeat &&
              !front.helpOpen() && (ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT) || (ev.key.key >= SDLK_F1 && ev.key.key <= SDLK_F10))) {
            // FUN_004e8ad0 event 0x16 at sea (+0x3CC == 0): a key command (FUN_004567b0) runs and the screen ends
            // (DAT_0062009c = 0xB). **assumption** A230: plain letters belong to the input field 50, so only keys with
            // a modifier or F1..F10 are commands here
            const int c = front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod));
            if (seaDialogCommand(c) != SeaDialogCmd::None) {
              front.jumpTo(FrontEnd::State::World);
              if (c != kCmdRadioScreen) SDL_PushEvent(&ev);
              break;
            }
          }
          if (front.seaCargo() && !ev.key.repeat && !front.helpOpen()) {
            // FUN_004ec240 event 0x16 (seaDialogCommand): a view command runs and the screen ends, a screen command
            // ends it and runs at sea (B opens the cargo screen again); the key is handed to the sea after closing -
            // the view is set before the first sea frame either way. Esc ends the dialog (FUN_00434760)
            const int c = front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod));
            if (c == kCmdExit) { front.leaveSeaCargo(); break; }
            if (seaDialogCommand(c) != SeaDialogCmd::None) {
              front.leaveSeaCargo();
              SDL_PushEvent(&ev);
              break;
            }
          }
          if (!ev.key.repeat && front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod)) == kCmdHelp) {
            // F12 in the dialogs (FUN_0047a500): the open help ends (id 200), else the help of the top dialog
            if (front.helpOpen()) front.closeHelp();
            else front.openHelp(front.helpTopic(), fb.px);
            break;
          }
          front.key(int(ev.key.key));
          break;
        case SDL_EVENT_KEY_UP:
          if (front.capturingKey()) front.captureKeyUp(dikCode(ev.key.scancode), keyMods(ev.key.mod));
          break;
        case SDL_EVENT_TEXT_INPUT: front.text(ev.text.text); break;
        default: break;
      }
    }
    if (!viewer) {
      music.play(musicFile(front.state() == FrontEnd::State::World || front.optionsAtSea() || front.seaCargo()
                               ? "SUBMARIN.MID" : "MENU.MID"));
      if (world)
        for (const DryDock::Dropped& d : front.takeOverboard()) world->dropOverboard(d.itemId, d.count, d.damage);
      music.update();
      front.update(uint32_t(SDL_GetTicks()));
      if (front.takeNetRequest()) netStart();
      if (front.takeScoresRequest()) {  // FUN_00479e40 -> FUN_004ac6c0: 0x23 to the server
        if (netC) netC->send(sarac::net::encodeScoresRequest(), sarac::net::Delivery::Reliable);
        else front.scoresReceived({});
      }
      if (netC && front.state() == FrontEnd::State::CodeName) {  // back at the login: leave the server
        netC->leave();
        netC.reset();
        remotes.clear();
        if (world) world->setRemoteSubs({});
        sarac::resetEconomy();  // single player table again
        sarac::resetMissions(true);
        sarac::pointsSink() = nullptr;  // single player: the own sum again
        netScoreEvents.clear();
        front.online = false;
        front.cityTrades.clear();
        front.salaryRequests.clear();
      }
      if (netC) netFrame();
      {  // FUN_0041bd30 from the front-end states (main menu, login, city choice ...): the jammer goes off
        const FrontEnd::State st = front.state();
        if (world && (st == FrontEnd::State::Intro || st == FrontEnd::State::CodeName || st == FrontEnd::State::MainMenu ||
                      st == FrontEnd::State::SelectCity || st == FrontEnd::State::Briefing))
          world->jammerOff();
      }
      if (front.quit()) running = false;
      if ((composedChars || front.wantsTextInput() || (world && world->radioTyping())) != textInput) {
        textInput = composedChars || front.wantsTextInput() || (world && world->radioTyping());
        if (textInput) SDL_StartTextInput(win); else SDL_StopTextInput(win);
      }
      if (world && front.transportRequest.first >= 0) {  // hub 198..201: transport ship (FUN_00552960)
        world->startTransport(front.transportRequest.first, front.cityNameBySel(front.transportRequest.second),
                              front.transportGoods);
        front.transportGoods.clear();
        front.transportRequest = {-1, 0};
      }
      if (world && front.cameraAddRequested) {  // PHOTO.DLG requests (camera list lives in Player)
        front.cameraAddRequested = false;
        // FUN_004d7b30 case 0x14 online: at the own refinery the name goes to the server first (0x7C); the camera is
        // made with its answer 0xA3
        const int own = netC && netC->state() == sarac::net::Client::State::Online ? world->ownRefineryNear() : -1;
        std::string nm = front.cameraAddName;
        while (!nm.empty() && (nm.front() == ' ' || nm.front() == '\t')) nm.erase(nm.begin());
        bool exists = false;
        for (const auto& c : front.player.cameras) exists = exists || c.name == nm;
        if (own >= 0 && !nm.empty() && !exists && netCamName.first < 0) {
          netCamName = {own, nm};
          netC->send(sarac::net::encode(sarac::net::RefineryName{uint8_t(own), 0, nm.substr(0, 31)}),
                     sarac::net::Delivery::Reliable);
          front.cameraAddName.clear();
        } else if (world->addCamera(front.cameraAddName)) {
          front.cameraAddName.clear();
        }
        front.setCameras(front.player.cameras);
      }
      if (world && front.cameraDeleteRequested >= 0) {
        world->deleteCamera(front.cameraDeleteRequested);
        front.cameraDeleteRequested = -1;
        front.setCameras(front.player.cameras);
      }
      {  // FUN_005339c0: leaving the sea frame for a screen (DAT_005dbd40 & 2) starts Movers_Tick as a 200-ms timer
        // (single player: DAT_0064efdc = 0); Flow_BackToSea FUN_00533a50 removes it. The city is entered through
        // Game_ExitWorld (FUN_00472530) instead - no timer there
        using St = FrontEnd::State;
        static St prevSt = St::Intro;
        static bool seaTimer = false;
        static uint64_t seaTimerLast = 0;
        const St st = front.state();
        const bool seaScreen = st == St::Department || st == St::Refinery || st == St::Navigation || st == St::Options;
        if (prevSt == St::World && seaScreen && world) {
          seaTimer = true;
          seaTimerLast = SDL_GetTicks();
          world->releaseInputs();  // FUN_0043eb80 + the keys of the sea (their key-up goes to the screen now)
        }
        if (!seaScreen) seaTimer = false;
        prevSt = st;
        if (seaTimer && world && SDL_GetTicks() - seaTimerLast >= 200) {
          const uint64_t n = SDL_GetTicks();
          world->backgroundTick(float(n - seaTimerLast) / 1000.0f);
          seaTimerLast = n;
        }
      }
      if (front.state() == FrontEnd::State::World) {
        static uint64_t last = SDL_GetTicks();
        if (world && front.cameraViewRequested >= 0) {
          world->viewCamera(front.cameraViewRequested);
          front.cameraViewRequested = -1;
        }
        const uint64_t nowT = SDL_GetTicks();
        ensureWorld();
        if (world->shipClassIndex() != front.player.shipClass) world->setShipClass(front.player.shipClass);  // Werft
        // a customer visit pending (DAT_006427fc) while the SARAC left the gate -> 0x79 byte 4 = 0
        if (front.refineryWaiting() >= 0 && world->dockableRefinery() != front.refineryWaiting()) front.refineryDockAbandoned();
        {  // ASK2JOIN may have changed the home city (+0x3C1)
          world->setHomeCity(front.homeCity >= 1 && front.homeCity <= 4 ? front.cityNameBySel(front.homeCity) : "",
                             front.homeCity);
        }
        if (front.leaveCityRequested && netC && netState == sarac::net::Client::State::Online && !cityLeave.waiting &&
            front.currentCitySel() > 0 && !world->combat()) {  // 0x3D FUN_004acc40 (Main 0x47248a)
          cityLeave = {true, front.currentCity, front.currentCitySel(), SDL_GetTicks(), {}};
          netC->send(sarac::net::encode(sarac::net::CitySaracsRequest{uint8_t(cityLeave.sel)}),
                     sarac::net::Delivery::Reliable);
        }
        if (front.leaveCityRequested && cityLeave.waiting && SDL_GetTicks() - cityLeave.since > kCityLeaveWaitMs)
          cityLeave.waiting = false;  // no answer: a random gate (below)
        if (front.leaveCityRequested && !cityLeave.waiting) {  // clicked the dock in the city screen
          front.leaveCityRequested = false;
          // without the server's answer (offline, combat, timeout) a random gate of all (asm 0x53228c:
          // FUN_0047b1f0(0, FUN_00422270() - 1)); online the answer already chose one (exitGateChosen)
          if (!exitGateChosen) world->chooseExitGate(front.currentCity, {});
          exitGateChosen = false;
          if (world->inCapsule() && !front.player.capsule) world->recoverFromCapsule();  // new SARAC bought
          world->undock(front.currentCity);
          netPlaced = true;
          // the transport ships flew on during the city stay (FUN_0041f8a0 -> FUN_00552ac0 with the city clock)
          if (cityStaySince) world->advanceTransports(int(SDL_GetTicks() - cityStaySince));
          cityStaySince = 0;
        } else if (front.leaveCityRequested) {  // waiting for the gate: nothing else, the finished docking least of all
        } else if (front.resumeAtSea) {  // dormant save: continue at sea ("Verlasse Ruhemodus", text 38)
          front.resumeAtSea = false;
          world->setSubWorldPose(front.player.seaX, front.player.seaY, front.player.seaZ, front.player.seaYaw);
          const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count();
          // FUN_004bb100: depth damage for the real time since the session ended (too deep -> escape capsule)
          if (front.player.dormantSince > 0) world->applySessionGapDamage(now - front.player.dormantSince);
          else if (front.player.dormantDeep) front.player.ship.takeDamage(100000, 0);  // old save without time
          front.player.dormant = front.player.dormantDeep = false;
        } else if (front.dormantConfirmed && world->combat()) {  // FUN_00479d10 case 6, combat: best list, no dormancy
          front.dormantConfirmed = false;
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          const auto rows = world->scoreRows();
          std::array<std::array<int, 3>, 4> teams{};
          for (int t = 0; t < 4 && size_t(t + 1) < rows.size(); ++t)
            teams[size_t(t)] = {rows[size_t(t + 1)].kills, rows[size_t(t + 1)].downed, rows[size_t(t + 1)].crashes};
          front.openScores(netC && netEntered, {rows[0].kills, rows[0].downed, rows[0].crashes}, teams);
        } else if (front.dormantConfirmed) {  // GO_DORM.DLG "Ok": countdown
          front.dormantConfirmed = false;
          world->startDormant();
        } else if (world->dormantDone()) {  // countdown over: the session ends at sea
          const Vec3 p = world->subPos();
          front.endSessionDormant(p.x, p.y, p.z, world->subYaw(), world->tooDeepForDormant());
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          world->cancelDormant();
        } else if (refineryKeyWait && (front.player.capsule || world->destroyed())) {  // FUN_004776d0: +0x190 -> mode 1
          refineryKeyWait = false;
        } else if (refineryKeyWait && pricesReady()) {  // A245: the table arrived - FUN_00435070(FUN_00501220)
          refineryKeyWait = false;
          std::vector<int> own;
          const auto& rs = world->refineries().refineries;
          for (size_t r = 0; r < rs.size(); ++r)
            if (rs[r].state == 1) own.push_back(int(r));
          if (!own.empty()) {
            world->stopSounds();
            front.openRefineryRemote(own);
          }
        } else if (world->capsuleReady() && front.mode == GameMode::Demo) {
          // demo: FUN_004bb610 (+0x224 >= 20000, DAT_0063971c == 4) -> FUN_005330f0 + FUN_00532b90 instead of the way home (A225)
          front.reviveDemo();
          world->setHomeCity(front.homeCity >= 1 && front.homeCity <= 4 ? front.cityNameBySel(front.homeCity) : "",
                             front.homeCity);
          world->reviveDemo();
        } else if (world->capsuleReady()) {  // escape capsule: home city, shipyard
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          front.enterCapsuleHome();
        } else if (front.teleportConfirmed) {  // TELEPORT.DLG "Ok"
          front.teleportConfirmed = false;
          world->teleportTo(front.nav.navX, front.nav.navZ, front.nav.height);
        } else if (front.navConfirmed) {  // map screen "Ok": autopilot to the navigation point
          front.navConfirmed = false;
          world->setNavPoint(front.nav.navX, front.nav.navZ, front.nav.height);
        } else if (front.leaveOutpostRequested) {  // left the outpost department
          front.leaveOutpostRequested = false;
          world->undockOutpost(front.currentOutpost);
          front.currentOutpost = -1;
        } else if (front.leaveRefineryRequested) {  // left the refinery screen
          front.leaveRefineryRequested = false;
          world->undockRefinery(front.refinery.index);
        } else if (const int tc = world->takeTowedIntoCity(); tc >= 1 && tc <= 6) {
          // A276: towed into the tower's city (FUN_004a33c0 -> FUN_00534950(city - 1) -> Game_ExitWorld)
          static const int kWorldOf[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY id -> world city index
          world->stopSounds();
          world->forceFeedbackOff();
          front.enterCity(kWorldOf[tc]);
          cityStaySince = SDL_GetTicks();
          if (netC && netState == sarac::net::Client::State::Online && !world->combat())  // own 0x01 code 3 as well
            netC->send(sarac::net::encode(sarac::net::CityEntered{0, uint8_t(tc)}), sarac::net::Delivery::Reliable);
        } else if (const int c = world->dockableCity(); c >= 0) {  // docking sequence finished (DAT_006439c0 = 2)
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          front.enterCity(c);
          cityStaySince = SDL_GetTicks();
          // A276: Game_ExitWorld FUN_00472530 -> 0x01 exit code 3 with the city (+0x3CC); a towed one follows
          if (const int sel = front.currentCitySel();
              netC && netState == sarac::net::Client::State::Online && !world->combat() && sel >= 1 && sel <= 6)
            netC->send(sarac::net::encode(sarac::net::CityEntered{0, uint8_t(sel)}), sarac::net::Delivery::Reliable);
        } else if (world->startDockingIfPossible()) {  // gate reached: door opens, the SARAC glides in
        } else if (const int r = world->dockableRefinery(); r >= 0 && pricesReady()) {  // docked at a refinery
          // online at another owner's refinery the customer screen waits for the server's answer to 0x79
          // (DAT_006427fc, FUN_004789a0); the SARAC is stopped once at the gate (FUN_004bc9f0) and may drive off
          const bool firstWait = front.refineryWaiting() != r;
          if (front.refineryDockReady(refineryInfo(r))) {
            world->dockRefinery();
            world->stopSounds();
            if (currentMixer) currentMixer->play(Sfx::DockOn, 0.8f);
            front.enterRefinery(refineryInfo(r));
          } else if (firstWait) {
            world->dockRefinery();
          }
        } else if (world->teleportPadEntered() >= 0) {  // landed on a city teleporter pad (mode 0x22)
          teleOld = fb.px;  // FUN_005300a0: the last sea picture for the cross-fade
          world->stopSounds();
          FrontEnd::NavInfo n;
          n.teleport = true;
          n.playerX = world->subPos().x;
          n.playerY = world->subPos().y;
          n.playerZ = world->subPos().z;
          n.sea = world->seaLevel();
          n.ground = [&](float x, float z) { return world->groundHeight(x, z); };
          n.cameras = front.player.cameras;
          n.height = 10;
          front.openNavigation(n);
        } else if (const int o = world->dockableOutpost(); o >= 0 && pricesReady()) {  // docked at an outpost (0x202 / 0x402)
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          if (currentMixer) currentMixer->play(Sfx::DockOn, 0.8f);
          front.enterOutpost(o, world->outposts()[size_t(o)].kind, world->outpostOwner(o));
        }
        if (keyHelp.open) {  // F1 (bit 0x4000000): the sea frame still runs Movers_Tick (FUN_00531580 calls
          // FUN_00533d40 every frame) with the inputs reset; the page stays on the screen
          world->releaseInputs();
          world->backgroundTick(std::min(0.1f, float(nowT - last) / 1000.0f));
          last = nowT;
          fb.px = keyHelpFb.px;
        } else if (front.helpOpen()) {  // F12 (mode 0x80000002): the help dialog over the last picture; the world goes
          // on with the 200-ms timer of FUN_005339c0
          world->releaseInputs();
          if (nowT - last >= 200) {
            world->backgroundTick(float(nowT - last) / 1000.0f);
            last = nowT;
          }
          fb.px = helpFrame;
          front.drawSub(fb);
        } else if (refineryKeyWait) {  // A245: mode 0x20000002 - the frame FUN_004776d0 runs only the timers
          // (FUN_00499a00) and the network check (FUN_00474060); the sea frame stands, the last picture stays and the
          // world goes on with the 200-ms timer of FUN_005339c0 (FUN_00531580 calls it before every mode switch)
          world->releaseInputs();
          if (nowT - last >= 200) {
            world->backgroundTick(float(nowT - last) / 1000.0f);
            last = nowT;
          }
        } else if (teleFade > 0) {  // FUN_005301a0(100): cross-fade old -> new picture, the world stands
          last = nowT;
          if (nowT >= teleFadeAt) {
            // FUN_0056d76a: per RGB565 channel group (new * (16 - k) + old * k) >> 4, k = 15 .. 1, >= 100 ms each
            const int k = teleFade, j = 16 - k;
            for (size_t p = 0; p < fb.px.size(); ++p) {
              const uint32_t o = teleOld[p], n = teleNew[p];
              fb.px[p] = o == n ? uint16_t(o)
                                : uint16_t((((n & 0xF81F) * j + (o & 0xF81F) * k) >> 4 & 0xF81F) +
                                           (((n & 0x07E0) * j + (o & 0x07E0) * k) >> 4 & 0x07E0));
            }
            teleFadeAt = nowT + 100;
            if (--teleFade == 0) {  // FUN_005301a0: effect 0x20 off, FUN_005302f0 frees the pictures
              world->teleportFadeDone();
              teleOld.clear();
              teleNew.clear();
            }
          }
        } else if (front.seaLoading()) {  // FUN_00472180 / FUN_005321a0: loading screen, the world stands
          last = nowT;
          front.draw(fb);
        } else if (front.leaveCityRequested) {  // the gate is not known yet: the world stands, the last picture stays
          last = nowT;
        } else {
          frameTimes[frameTimeIdx] = uint32_t(nowT - last);  // DAT_005dbd58[DAT_00643d20] = DAT_00640e70
          frameTimeIdx = (frameTimeIdx + 1) & 15;
          simStart = SDL_GetTicks();
          world->joystickFrame(joyRaw, front.joyCalib,
                               {front.joyOpts.stick, front.joyOpts.rudder, front.joyOpts.throttle}, false);
          world->update(std::min(0.1f, float(nowT - last) / 1000.0f));
          if (int mx, my; world->takeMouseWarp(mx, my)) {  // FUN_00492070 SetMousePosition (beam on)
            float wx = 0, wy = 0;
            if (SDL_RenderCoordinatesToWindow(ren, float(mx), float(my), &wx, &wy)) SDL_WarpMouseInWindow(win, wx, wy);
          }
          showWorldMsg();
          last = nowT;
          drawWorld();
          seaFramePresent = true;
          // FUN_00531580 0x531f34: Player +0x3E4 (set by the teleport FUN_004c2e70) -> FUN_00530110 keeps this picture
          // as the new one and shows the old one, TELEPORT (9) at the player, flag cleared
          if (world->takeTeleportArrival() && teleOld.size() == fb.px.size()) {
            teleNew = fb.px;
            fb.px = teleOld;
            teleFade = 15;
            teleFadeAt = nowT;
            if (currentMixer) currentMixer->play(Sfx::Teleport, 0.8f);
          }
        }
      } else {
        // dialogs at sea: PROXI lamp 398 (FUN_00445120: steady in states 3/6, else the 500-ms blink) and the second
        // sonar view in widget 399 (FUN_004447f0) - live, the world goes on with the 200-ms timer
        if (world && front.seaWidgets()) front.setProxiLamp(world->warningLampOn());
        front.draw(fb);
        drawLogin();
        if (int sx, sy, sw, sh; world && front.seaWidgets() && !front.helpOpen() && front.sonarWidget(sx, sy, sw, sh))
          world->drawMiniSonarAt(fb.data(), sx, sy, sw, sh);
      }
    }
    if (world) {
      world->setForceFeedback(front.joyOpts.ff, ffReady);  // DAT_0060f2d1 / DAT_0063a7d8
      runForceFeedback(world->takeFfCmds());
    }
    if (!front.joyOpts.ff && ffRunning) runForceFeedback({World::FfCmd{}});  // option switched off
    setSpring(front.joyOpts.ff);  // FUN_0048d4b0 EDX: the spring belongs to the force-feedback device
    if (rumble) {  // own addition A184: the mixed motor levels, refreshed before the 200-ms rumble runs out
      const uint64_t now = SDL_GetTicks();
      uint16_t lo = 0, hi = 0;
      if (front.joyOpts.ff) rumbleMix.levels(int64_t(now), lo, hi);
      else rumbleMix.stopAll();
      if (lo != rumbleLow || hi != rumbleHigh || ((lo || hi) && now - rumbleAt >= 100)) {
        SDL_RumbleJoystick(joystick, lo, hi, 200);
        rumbleLow = lo;
        rumbleHigh = hi;
        rumbleAt = now;
      }
    }
    const uint64_t presentStart = SDL_GetTicks();  // DAT_00643d1c: FUN_00530780 (A173)
    SDL_UpdateTexture(tex, nullptr, fb.data(), kW * 2);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_RenderTexture(ren, tex, nullptr, nullptr);
    SDL_RenderPresent(ren);
    if (seaFramePresent) drawMs = int(SDL_GetTicks() - presentStart);
    seaFramePresent = false;
  }
  front.save();
  if (netC) netC->leave();
  netC.reset();
  netT.reset();
  if (netInit) sarac::net::shutdownNetworking();
  if (haptic) SDL_CloseHaptic(haptic);
  if (gamepad) SDL_CloseGamepad(gamepad);
  else if (joystick) SDL_CloseJoystick(joystick);
  if (audio) SDL_DestroyAudioStream(audio);
  SDL_DestroyTexture(tex);
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
