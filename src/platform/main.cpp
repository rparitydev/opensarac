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
//   --event-track  (with --state world: every key through the event handler at sea, prints a fingerprint)
//   opensarac --midi-wav <in.mid> <out.wav> [s]         render a MIDI file with the built-in synth (listening test)
//   opensarac --connect <ip:port> [--name <player>] [--arena n]  Multiplayer: "Spiel" in the main menu connects to the
//                                                       sarac_server (NET_ENT.DLG) with the agent name and the game
//                                                       chosen in CODENAME, then plays online
// F: fullscreen. Rendering: 640x480 RGB565 framebuffer like SARAC.EXE, scaled with letterboxing.
#include <ctime>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>  // only here: on Windows it defines main/WinMain (SDL_main_impl.h) in every file that includes it

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <cstring>
#include <optional>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "net/message.h"
#include "opensarac_version.h"
#include "core/edition.h"
#include "core/game_install.h"
#include "core/own_texts.h"
#include "core/parse_number.h"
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
#include "online/session.h"
#include "platform/joystick_sdl.h"
#include "platform/keys_sdl.h"
#include "platform/screen_sdl.h"
#include "platform/setup_sdl.h"
#include "render/compose.h"
#include "platform/music.h"
#include "platform/app.h"
#include "platform/setup_sdl.h"

namespace fs = std::filesystem;
using namespace sarac;

namespace {
// --help: the options for players; the developer options (headless screenshots etc.) are listed in the source
std::string usageText() {
  return std::string("OpenSARAC ") + OPENSARAC_VERSION +
         " - a reimplementation of The SARAC Project (needs your own copy of the original game)\n"
         "\n"
         "usage: opensarac [options]\n"
         "\n"
         "  --data <dir>          the directory of the original game (with SARAC.EXE and DATA.ALL); otherwise\n"
         "                        OPENSARAC_DATA or \"GameDir = <dir>\" in the user configuration\n"
         "  --res <w>x<h>|window  the size of the 3D view (default 640x480 as the original; the cockpit, displays and\n"
         "                        dialogs stay 4:3 in the middle); otherwise \"Resolution = ..\" in the user configuration\n"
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

// the options (the developer options of the headless screenshots are listed in the head of this file)
int AppOptions::parse(int argc, char** argv) {
  // the value of a numeric option must be a number within its bounds; otherwise a message and the start ends (status 2)
  const auto intArg = [](const char* option, const char* text, long long lo, long long hi, int& out) {
    const std::optional<long long> value = sarac::parseInteger(text, lo, hi);
    if (value) out = static_cast<int>(*value);
    else std::fprintf(stderr, "invalid value for %s: \"%s\" (%lld..%lld)\n", option, text, lo, hi);
    return value.has_value();
  };
  const auto decimalArg = [](const char* option, const char* text, double lo, double hi, float& out) {
    const std::optional<double> value = sarac::parseDecimal(text, lo, hi);
    if (value) out = static_cast<float>(*value);
    else std::fprintf(stderr, "invalid value for %s: \"%s\" (%g..%g)\n", option, text, lo, hi);
    return value.has_value();
  };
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
    if (!std::strcmp(argv[i], "--event-track")) { shotEventTrack = true; continue; }  // headless: key event fingerprint
    if (!std::strcmp(argv[i], "--f12")) { shotHelp = true; continue; }  // headless: F12 help of the shown screen
    if (!std::strcmp(argv[i], "--keyhelp") && i + 1 < argc) { if (!intArg("--keyhelp", argv[++i], 0, 100, shotKeyHelp)) return 2; continue; }  // F1 page
    if (!std::strcmp(argv[i], "--data") && i + 1 < argc) dataArg = argv[++i];
    else if (!std::strcmp(argv[i], "--shot") && i + 1 < argc) shotPath = argv[++i];
    else if (!std::strcmp(argv[i], "--asset") && i + 1 < argc) shotAsset = argv[++i];
    else if (!std::strcmp(argv[i], "--state") && i + 1 < argc) shotState = argv[++i];
    else if (!std::strcmp(argv[i], "--okbox") && i + 1 < argc) shotOkBox = argv[++i];  // headless: show an OK box
    else if (!std::strcmp(argv[i], "--gfx") && i + 1 < argc) shotGfx = argv[++i];  // headless: ground,objects,visual,size
    else if (!std::strcmp(argv[i], "--question") && i + 1 < argc) shotQuestion = argv[++i];  // headless: yes/no box
    else if (!std::strcmp(argv[i], "--okcancel") && i + 1 < argc) shotOkCancel = argv[++i];  // headless: OK/cancel
    else if (!std::strcmp(argv[i], "--lang") && i + 1 < argc) langArg = argv[++i];
    else if (!std::strcmp(argv[i], "--res") && i + 1 < argc) resArg = argv[++i];
    else if (!std::strcmp(argv[i], "--viewer")) viewer = true;
    else if (!std::strcmp(argv[i], "--connect") && i + 1 < argc) netAddr = argv[++i];
    else if (!std::strcmp(argv[i], "--offline")) netOffline = true;
    else if (!std::strcmp(argv[i], "--name") && i + 1 < argc) netName = argv[++i];
    else if (!std::strcmp(argv[i], "--password-file") && i + 1 < argc) netPasswordFile = argv[++i];
    else if (!std::strcmp(argv[i], "--arena") && i + 1 < argc) { if (!intArg("--arena", argv[++i], 0, 10, netArena)) return 2; }
    else if (!std::strcmp(argv[i], "--view") && i + 1 < argc) shotView = argv[++i];   // cockpit|external|forward|seraphim
    else if (!std::strcmp(argv[i], "--effect") && i + 1 < argc) shotEffect = argv[++i];
    else if (!std::strcmp(argv[i], "--clicks") && i + 1 < argc) clicks = argv[++i];
    else if (!std::strcmp(argv[i], "--beam")) shotBeam = true;
    else if (!std::strcmp(argv[i], "--dockdevice")) shotDockDevice = true;
    else if (!std::strcmp(argv[i], "--boxes")) shotBoxes = true;
    else if (!std::strcmp(argv[i], "--nocull")) shotNoCull = true;
    else if (!std::strcmp(argv[i], "--orbit") && i + 1 < argc) { if (!intArg("--orbit", argv[++i], 0, 5, shotOrbit)) return 2; }
    else if (!std::strcmp(argv[i], "--sonarview") && i + 1 < argc) { if (!intArg("--sonarview", argv[++i], 0, 10, shotSonarView)) return 2; }
    else if (!std::strcmp(argv[i], "--school")) shotSchool = true;
    else if (!std::strcmp(argv[i], "--debris") && i + 1 < argc) { if (!decimalArg("--debris", argv[++i], 0, 600000, shotDebris)) return 2; }
    else if (!std::strcmp(argv[i], "--capsule") && i + 1 < argc) { if (!decimalArg("--capsule", argv[++i], 0, 600, shotCapsule)) return 2; }
    else if (!std::strcmp(argv[i], "--damage") && i + 1 < argc) { if (!intArg("--damage", argv[++i], 0, 10000000, shotDamage)) return 2; }
    else if (!std::strcmp(argv[i], "--mode") && i + 1 < argc) { if (!intArg("--mode", argv[++i], 0, 5, shotMode)) return 2; }
    else if (!std::strcmp(argv[i], "--home") && i + 1 < argc) { if (!intArg("--home", argv[++i], 0, 4, shotHome)) return 2; }
    else if (!std::strcmp(argv[i], "--armor") && i + 1 < argc) { if (!intArg("--armor", argv[++i], 0, 100, shotArmor)) return 2; }
    else if (!std::strcmp(argv[i], "--launcher-type") && i + 1 < argc) shotLauncherKw = argv[++i];
    else if (!std::strcmp(argv[i], "--fire") && i + 1 < argc) { if (!decimalArg("--fire", argv[++i], 0, 600, shotFire)) return 2; }
    else if (!std::strcmp(argv[i], "--launcher") && i + 1 < argc) { if (!intArg("--launcher", argv[++i], 0, 10, shotLaunchers)) return 2; }
    else if (!std::strcmp(argv[i], "--mouse") && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &mouseX, &mouseY);
    else if (!std::strcmp(argv[i], "--sim") && i + 1 < argc) { if (!decimalArg("--sim", argv[++i], 0, 3600, simSeconds)) return 2; }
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
    if (sarac::net::validPlayerName(on.name)) netName = on.name;
    storeChoices = true;
    {  // A309: the saved servers, ';'-separated, the last used first
      const std::string f = install::valueFromConfig(install::userConfigFile(), "Favorites").value_or("");
      for (size_t p = 0; p <= f.size();) {
        const size_t e = std::min(f.find(';', p), f.size());
        if (std::string a = f.substr(p, e - p); sarac::net::parseAddress(a) && netFavorites.size() < FrontEnd::kMaxFavorites)
          netFavorites.push_back(a);
        p = e + 1;
      }
    }
    if (!on.server.empty()) {
      std::printf("online: %s%s\n", on.server.c_str(),
                  on.serverFromConfig ? " (from the user configuration; --offline for single player)" : "");
    }
  }
  return -1;
}

int main(int argc, char** argv) {
  if (argc >= 4 && !std::strcmp(argv[1], "--midi-wav")) {  // listening test: <in.mid> <out.wav> [seconds] (A143 synth)
    std::ifstream f(argv[2], std::ios::binary);
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    MidiSong song;
    if (!parseMidi(data, song)) { std::fprintf(stderr, "not a MIDI file: %s\n", argv[2]); return 1; }
    const int rate = 44100;
    int secs = int(song.length) + 1;
    if (argc > 4) {
      const std::optional<long long> given = sarac::parseInteger(argv[4], 1, 3600);
      if (!given) { std::fprintf(stderr, "invalid length in seconds: \"%s\" (1..3600)\n", argv[4]); return 2; }
      secs = static_cast<int>(*given);
    }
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
  AppOptions o;
  if (const int r = o.parse(argc, argv); r >= 0) return r;
  // the user's own installation of the original game (core/game_install.h)
  install::Located where = install::locate(o.dataArg, argv[0]);
  install::Check inst = install::check(where.dir);
  // A311: nothing usable found and the choice was not the command line's or the environment's: the player picks it
  if (!inst.ok && o.shotPath.empty() && where.source != "command line" && where.source != "OPENSARAC_DATA") {
    if (!runSetup(where, inst, ownTextDir(argv[0]))) return 1;
    where = install::locate(o.dataArg, argv[0]);
    inst = install::check(where.dir);
  }
  const fs::path dataDir = where.dir;
  std::string err;
  auto vfs = inst.ok ? Vfs::open(dataDir, &err) : nullptr;
  if (!vfs) {
    const std::string msg = install::howTo(where, inst) + (err.empty() ? "" : "(" + err + ")\n");
    if (o.shotPath.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenSARAC", msg.c_str(), nullptr);
    std::fprintf(stderr, "%s", msg.c_str());
    return 1;
  }
  for (const std::string& n : inst.notes) std::fprintf(stderr, "game data: %s\n", n.c_str());
  // the language edition of the data (core/edition.h): --lang, else "Language =" of the user configuration, else
  // detected from the files present; shown on the console and in the window title
  {
    std::string want = o.langArg;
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
      if (o.shotPath.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenSARAC", msg.c_str(), nullptr);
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

  // A314: the screen size (--res, else Resolution in the user configuration); other sizes than 640x480 draw the scene
  // at that size and the 640x480 picture on top (render/compose.h)
  screen::Size scrSize;
  {
    const std::string want = !o.resArg.empty() ? o.resArg
                             : o.shotPath.empty() ? install::valueFromConfig(install::userConfigFile(), "Resolution").value_or("")
                                                : std::string();
    if (!want.empty()) {
      if (auto s = screen::parse(want)) {
        scrSize = *s;
      } else {
        std::fprintf(stderr, "unknown screen size '%s' (use 640x480, <w>x<h> or window)\n", want.c_str());
        return 1;
      }
    }
    if (scrSize.window && !o.shotPath.empty()) scrSize = {1280, 720, false};  // pictures: no window to follow
  }
  App app(std::move(o), std::move(vfs), std::move(ownTexts), scrSize);
  if (!app.shotPath.empty()) return app.shot();
  return app.run();
}
