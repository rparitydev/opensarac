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
#include "online/session.h"
#include "platform/joystick_sdl.h"
#include "platform/keys_sdl.h"
#include "platform/screen_sdl.h"
#include "platform/setup_sdl.h"
#include "render/compose.h"
#include "platform/music.h"

namespace fs = std::filesystem;
using namespace sarac;

namespace {
constexpr int kW = kScreenW, kH = kScreenH;

bool writeBmp(const std::string& path, const std::vector<uint16_t>& fb, int kW = sarac::kScreenW, int kH = sarac::kScreenH) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const uint32_t rowBytes = uint32_t(kW) * 3 + uint32_t(-kW * 3 & 3), size = 54 + rowBytes * uint32_t(kH);  // rows padded to 4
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
      {"login-wrong", FrontEnd::State::NetEnter}, {"login-update", FrontEnd::State::NetEnter},
      {"login-older", FrontEnd::State::NetEnter}, {"netlost", FrontEnd::State::NetLost},
      {"codename-server", FrontEnd::State::CodeName}, {"server-prompt", FrontEnd::State::CodeName},
      {"login-known", FrontEnd::State::NetEnter}, {"login-change", FrontEnd::State::NetEnter}};
  return m;
}

// Maps window coordinates to the 640x480 logical framebuffer (A314: through the screen in other sizes).
bool toLogical(SDL_Renderer* ren, float wx, float wy, int& lx, int& ly, const SdlScreen* scr) {
  if (scr) return scr->toUi(wx, wy, lx, ly);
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
  std::vector<std::string> netFavorites;  // A309: "Favorites =" of opensarac.cfg (the saved servers)
  bool storeChoices = false;              // A309: the server / name chosen in the game go to opensarac.cfg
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
  std::string resArg;   // --res: the screen size (A314), else "Resolution = .." of the user configuration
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
    else if (!std::strcmp(argv[i], "--res") && i + 1 < argc) resArg = argv[++i];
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
  // the user's own installation of the original game (core/game_install.h)
  install::Located where = install::locate(dataArg, argv[0]);
  install::Check inst = install::check(where.dir);
  // I13 / A311: nothing usable found and the choice was not the command line's or the environment's: the player picks it
  if (!inst.ok && shotPath.empty() && where.source != "command line" && where.source != "OPENSARAC_DATA") {
    if (!runSetup(where, inst, ownTextDir(argv[0]))) return 1;
    where = install::locate(dataArg, argv[0]);
    inst = install::check(where.dir);
  }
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
  // A314: the screen size (--res, else Resolution in the user configuration); other sizes than 640x480 draw the scene
  // at that size and the 640x480 picture on top (render/compose.h)
  screen::Size scrSize;
  {
    const std::string want = !resArg.empty() ? resArg
                             : shotPath.empty() ? install::valueFromConfig(install::userConfigFile(), "Resolution").value_or("")
                                                : std::string();
    if (!want.empty()) {
      if (auto s = screen::parse(want)) {
        scrSize = *s;
      } else {
        std::fprintf(stderr, "unknown screen size '%s' (use 640x480, <w>x<h> or window)\n", want.c_str());
        return 1;
      }
    }
    if (scrSize.window && !shotPath.empty()) scrSize = {1280, 720, false};  // pictures: no window to follow
  }
  std::vector<uint16_t> sceneBuf, sceneBase;
  int sceneW = 640, sceneH = 480;
  bool sceneFrame = false;
  std::unique_ptr<SdlScreen> scr;
  auto sceneSizeNow = [&](int& W, int& H) {  // the scene's size this frame (A314)
    if (scr) scr->sceneSize(W, H);
    else W = scrSize.w, H = scrSize.h;
  };
  // A319: the rendered city at the screen's size (its 640x480 picture is the dialog's background); A320: the login
  // screens' live scene and its 640x480 picture
  std::vector<uint16_t> cityWide, loginWide, loginBase;
  int cityWideW = 0, cityWideH = 0, loginW = 0, loginH = 0;
  uint64_t loginAt = 0;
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
    if (scrSize.original()) {
      world->renderCityView(c, cfb, ids);
      cityWideW = cityWideH = 0;
      return;
    }
    // A319: once at the screen's size, the picture and the regions for the dialog scaled down the same way
    sceneSizeNow(cityWideW, cityWideH);
    std::vector<uint8_t> wideIds;
    world->renderCityView(c, cityWide, wideIds, cityWideW, cityWideH);
    cfb.assign(size_t(kW) * kH, 0);
    ids.assign(size_t(kW) * kH, 0);
    screen::downscale(cityWide.data(), cityWideW, cityWideH, cfb.data());
    screen::downscale(wideIds.data(), cityWideW, cityWideH, ids.data());
  };
  // A319 / A320: before the dialog is drawn - a scene behind it at the screen's size (sceneBuf, sceneBase) where its
  // background is the rendered city or the login still; at 640x480 the login scene replaces the still directly
  auto prepareBackdrop = [&](uint64_t ms) {
    int W = 0, H = 0;
    sceneSizeNow(W, H);
    if (scrSize.original()) W = kW, H = kH;  // the scene at 640x480 is the dialog's background itself
    if (front.loginBackdrop()) {
      ensureWorld();
      if (loginW != W || loginH != H || ms - loginAt >= 33 || ms < loginAt) {  // at most ~30 pictures a second
        loginW = W;
        loginH = H;
        loginAt = ms;
        loginWide.resize(size_t(W) * H);
        world->drawMenuScene(loginWide.data(), W, H, double(ms));
        loginBase.assign(size_t(kW) * kH, 0);
        screen::downscale(loginWide.data(), W, H, loginBase.data());
      }
      front.setLoginScene(&loginBase);
      if (scrSize.original()) return;
      sceneBuf = loginWide;
      sceneBase = loginBase;
    } else if (front.cityBackdrop() && !scrSize.original()) {  // at 640x480 the city is the background itself
      if (cityWideW != W || cityWideH != H) front.refreshCityBg();  // another size (window, options)
      if (cityWideW != W || cityWideH != H || front.cityBackground().size() != size_t(kW) * kH) return;
      sceneBuf = cityWide;
      sceneBase = front.cityBackground();
    } else {
      return;
    }
    sceneW = W;
    sceneH = H;
    sceneFrame = true;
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
    if (scrSize.original()) {
      world->draw(fb.data());
    } else {  // A314
      if (scr) scr->sceneSize(sceneW, sceneH);
      else sceneW = scrSize.w, sceneH = scrSize.h;
      sceneBuf.resize(size_t(sceneW) * sceneH);
      world->drawScene(sceneBuf.data(), sceneW, sceneH);
      screen::downscale(sceneBuf.data(), sceneW, sceneH, fb.data());
      sceneBase = fb.px;
      sceneFrame = true;
      world->drawOverlays(fb.data());
    }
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
  // A309: CODENAME's server line (own texts) and the server prompt
  auto drawServer = [&] {
    if (front.state() != FrontEnd::State::CodeName) return;
    const Font* f = hudUi.font(13);
    if (!f) return;
    const FrontEnd::ServerPrompt& sp = front.serverPrompt();
    if (!sp.active) {
      const std::string t = front.netAddress.empty() ? ownTexts.get("server.none") : ownTexts.get("server.line", {front.netAddress});
      hudUi.drawText(fb, *f, 320 - f->textWidth(t) / 2, FrontEnd::kServerLineY + 6, t, 0x17FB);
      return;
    }
    std::vector<std::pair<std::string, uint16_t>> lines;
    lines.push_back({ownTexts.get("server.ask"), uint16_t(0xFFFF)});
    lines.push_back({sp.text + "_", uint16_t(0xFFE0)});
    if (!front.favorites.empty())
      lines.push_back({ownTexts.get("server.saved", {std::to_string(sp.fav + 1), std::to_string(front.favorites.size())}),
                       uint16_t(0x07FF)});
    lines.push_back({ownTexts.get(sp.note.empty() ? "server.keys" : sp.note), uint16_t(sp.note.empty() ? 0x07FF : 0xFBE0)});
    const int step = 20, h = step * int(lines.size()) + 12, y0 = 300;
    for (int y = y0; y < y0 + h; ++y)
      for (int x = 60; x < 580; ++x)
        fb.px[size_t(y) * 640 + size_t(x)] = y == y0 || y == y0 + h - 1 || x == 60 || x == 579 ? 0x07FF : 0x0000;
    for (size_t i = 0; i < lines.size(); ++i)
      hudUi.drawText(fb, *f, 320 - f->textWidth(lines[i].first) / 2, y0 + 8 + step * int(i), lines[i].first, lines[i].second);
  };
  // A310: a short own notice on any screen (OnlineSession::Hooks::notice)
  std::string noticeKey;
  uint64_t noticeUntil = 0;
  auto drawNotice = [&] {
    if (noticeKey.empty() || SDL_GetTicks() > noticeUntil) return;
    if (const Font* f = hudUi.font(13)) {
      const std::string t = ownTexts.get(noticeKey);
      hudUi.drawText(fb, *f, 320 - f->textWidth(t) / 2, 462, t, 0x07E0);
    }
  };
  auto drawLogin = [&] {
    drawNotice();
    drawServer();
    if (front.state() != FrontEnd::State::NetEnter) return;
    const FrontEnd::PasswordPrompt& p = front.passwordPrompt();
    const Font* f = hudUi.font(13);
    if (!f || (!p.active && front.loginNote().empty())) return;
    std::vector<std::pair<std::string, uint16_t>> lines;
    if (p.active) {
      const char* ask = p.change ? (p.repeat ? "login.repeat" : "login.change")  // A310
                                 : !p.newAccount ? "login.ask" : p.repeat ? "login.repeat" : "login.new";
      lines.push_back({ownTexts.get(ask, {front.playerName}), uint16_t(0xFFFF)});
      lines.push_back({std::string(std::min<size_t>(p.chars, 40), '*') + "_", uint16_t(0xFFE0)});
      const char* keys = p.newAccount || p.change ? "login.keys" : "login.keys.known";  // A310: F3 for a known name
      lines.push_back({ownTexts.get(p.note.empty() ? keys : p.note), uint16_t(p.note.empty() ? 0x07FF : 0xFBE0)});
    } else {
      for (const FrontEnd::NoteLine& n : front.loginNote())
        lines.push_back({ownTexts.get(n.key, n.args), uint16_t(n.key == "login.download" ? 0x07FF : 0xFBE0)});
    }
    const int step = 20, h = step * int(lines.size()) + 12, y0 = 360;
    for (int y = y0; y < y0 + h; ++y)
      for (int x = 60; x < 580; ++x)
        fb.px[size_t(y) * 640 + size_t(x)] = y == y0 || y == y0 + h - 1 || x == 60 || x == 579 ? 0x07FF : 0x0000;
    for (size_t i = 0; i < lines.size(); ++i)
      hudUi.drawText(fb, *f, 320 - f->textWidth(lines[i].first) / 2, y0 + 8 + step * int(i), lines[i].first, lines[i].second);
  };

  // ---- headless screenshot ----
  // A316: the sizes of the list "Bildschirmauflösung" (graphics options) after the original stages; Ok keeps the choice
  // as Resolution in the user configuration
  {
    std::vector<screen::Size> offer = screen::parseList(
        install::valueFromConfig(install::userConfigFile(), "Resolutions").value_or(std::string(screen::kOfferedSizes)));
    if (!scrSize.original() && !scrSize.window &&
        std::none_of(offer.begin(), offer.end(), [&](const screen::Size& s) { return s.w == scrSize.w && s.h == scrSize.h; }))
      offer.push_back(scrSize);  // the size of the command line or the configuration is always in the list
    for (const screen::Size& s : offer) front.screenChoices.push_back({screen::value(s), screen::label(s)});
    front.screenChoices.push_back({"window", ownTexts.get("graphics.window")});
    front.graphics.screen = screen::value(scrSize);
    front.onScreenSaved = [](const std::string& v) {
      std::string err;
      if (!install::setConfigValue(install::userConfigFile(), "Resolution", v, &err)) std::fprintf(stderr, "%s\n", err.c_str());
    };
  }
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
        prepareBackdrop(0);  // A319 / A320
        front.draw(fb);
        if (int sx, sy, sw, sh; world && front.seaWidgets() && front.sonarWidget(sx, sy, sw, sh))
          world->drawMiniSonarAt(fb.data(), sx, sy, sw, sh);
      }
    }
    if (shotState == "codename-server" || shotState == "server-prompt") {  // A309
      front.favorites = {"sarac.example.org:27100", "192.168.1.20"};
      front.netAddress = front.favorites[0];
      if (shotState == "server-prompt") {
        front.openServerPrompt();
        front.key(0x40000052);  // Up: the older saved server
      }
      front.draw(fb);
      drawLogin();
    }
    if (front.state() == FrontEnd::State::NetEnter) {
      if (shotState == "login-wrong") {
        front.netProgress(FrontEnd::NetStep::LoginFailed);
        front.setLoginNote("login.wrong");
      } else if (shotState == "login-update" || shotState == "login-older") {  // I27: a server of another version
        const int other = shotState == "login-update" ? sarac::net::kProtocolVersion + 1 : sarac::net::kProtocolVersion - 1;
        const std::string text = sarac::net::versionRejectText(other, shotState == "login-update" ? "9.9.9" : "1.0.0",
                                                               OPENSARAC_RELEASES_URL);
        front.netProgress(FrontEnd::NetStep::LoginFailed);
        front.setLoginNote(OnlineSession::versionNote(text));
      } else {
        front.askPassword(shotState == "login-new");
        front.text("12345");
        if (shotState == "login-change") {  // A310: F3 after the old password, the new one typed
          front.key(0x4000003C);
          front.text("abcdefghij");
        }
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
    if (sceneFrame)  // A314: the whole screen
      return writeBmp(shotPath, screen::compose(sceneBuf.data(), sceneW, sceneH, fb.data(), sceneBase.data()), sceneW, sceneH)
                 ? 0 : 1;
    if (!scrSize.original()) {  // A317: without a scene the picture in the middle, blurred sides
      std::vector<uint32_t> small(size_t(screen::kBlurW) * screen::kBlurH);
      screen::blurred(fb.data(), small.data());
      return writeBmp(shotPath, screen::composeFlat(fb.data(), scrSize.w, scrSize.h, small.data()), scrSize.w, scrSize.h)
                 ? 0 : 1;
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
  const bool fixedSize = !scrSize.original() && !scrSize.window;  // A314: the window starts at the chosen size
  if (!SDL_CreateWindowAndRenderer(windowTitle.c_str(), fixedSize ? scrSize.w : kW * 2, fixedSize ? scrSize.h : kH * 2,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren)) {
    std::fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
    return 1;
  }
  // A317: the sides beside the 4:3 picture blurred, unless "Borders = black" in the user configuration
  const bool blurSides = install::valueFromConfig(install::userConfigFile(), "Borders").value_or("blur") != "black";
  // A314 / A316: switch the screen size (at the start and when the graphics options choose another); 640x480 goes the
  // same way (A317: blurred sides in a wider window or in full screen)
  SDL_SetRenderLogicalPresentation(ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
  auto applyScreen = [&](const screen::Size& s) {
    scrSize = s;
    sceneFrame = false;
    scr = std::make_unique<SdlScreen>(ren, win, s, blurSides);
    if (!s.original() && !s.window && !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) {
      // the window at the size, scaled down (aspect kept) when the desktop is smaller; the scene keeps its size
      int ww = s.w, wh = s.h;
      SDL_Rect ub;
      if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win), &ub) && ub.w > 0 && ub.h > 0) {
        const screen::Rect r = screen::fit(ub.w, ub.h * 9 / 10, s.w, s.h);  // room for the title bar
        if (r.w < ww) ww = r.w, wh = r.h;
      }
      SDL_SetWindowSize(win, ww, wh);
    }
  };
  applyScreen(scrSize);
  SDL_SetRenderVSync(ren, 1);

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
  // joystick / gamepad and force feedback (platform/joystick_sdl.h)
  SdlJoystick joy;
  {
    const SdlJoystick::Caps c = joy.open();
    front.joyCaps.present = c.present;
    front.joyCaps.throttle = c.throttle;
    front.joyCaps.rudder = c.rudder;
    front.joyCaps.ff = c.ff;
  }
  std::vector<uint16_t> teleOld, teleNew;  // DAT_00643d08 / DAT_00643d0c
  int teleFade = 0;                        // DAT_00643d10
  uint64_t teleFadeAt = 0;                 // DAT_00643d14 + 100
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
  // and the others are shown (docs/server.md). The session itself is SDL-free (online/session.h)
  OnlineSession::Hooks netHooks;
  netHooks.now = [] { return int64_t(SDL_GetTicks()); };
  netHooks.notice = [&](const std::string& key) {
    noticeKey = key;
    noticeUntil = SDL_GetTicks() + 6000;
  };
  netHooks.showMsg = [&](const std::string& m, uint64_t ms, bool silent) { showMsg(m, ms, silent); };
  netHooks.cockpitQuestion = [&](bool asked) {
    if (!asked && worldMsgQuestion) { worldMsg.clear(); worldMsgQuestion = false; }
    if (asked) worldMsgQuestion = true;
  };
  OnlineSession net(front, world, std::move(netHooks));
  front.cityRadio = [&](FrontEnd::RadioLink& l) { return net.cityRadio(l); };
  if (!netAddr.empty() && !viewer) {  // the connection starts from the main menu (FrontEnd::State::NetEnter)
    front.netAddress = netAddr;
    front.arena = netArena >= 1 && netArena <= 10 ? netArena : 1;
  }
  if (!netName.empty() && !viewer) front.playerName = netName;
  // A309: the server line of CODENAME and its prompt
  front.favorites = netFavorites;
  if (!netAddr.empty() && std::find(front.favorites.begin(), front.favorites.end(), netAddr) == front.favorites.end()) {
    front.favorites.insert(front.favorites.begin(), netAddr);
    if (front.favorites.size() > FrontEnd::kMaxFavorites) front.favorites.resize(FrontEnd::kMaxFavorites);
  }
  front.validServer = [](const std::string& a) { return sarac::net::parseAddress(a).has_value(); };
  std::string appliedScreen = front.graphics.screen;
  // A313: the device key (DeviceKey = off in the user configuration: password logins only)
  if (shotPath.empty() && install::valueFromConfig(install::userConfigFile(), "DeviceKey").value_or("on") != "off")
    net.deviceKeyFile = install::userConfigDir() / "opensarac.key";
  if (!netPasswordFile.empty()) {
    std::string err;
    if (!net.readPasswordFile(netPasswordFile, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 2;
    }
  }
  bool running = true;
  while (running) {
    if (front.graphics.screen != appliedScreen) {  // A316: chosen in the graphics options (Abbrechen takes it back)
      appliedScreen = front.graphics.screen;
      if (const auto s = screen::parse(appliedScreen.empty() ? "640x480" : appliedScreen)) applyScreen(*s);
    }
    SDL_Event ev;
    joy.poll();
    front.joyRaw = joy.raw();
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
      // F outside the sea and not while a text field takes input (a name with "f" switched the screen); Alt+Enter
      // everywhere
      if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat &&
          ((ev.key.key == SDLK_F && front.state() != FrontEnd::State::World && !front.wantsTextInput() &&
            !(ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) ||
           ((ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER) && (ev.key.mod & SDL_KMOD_ALT)))) {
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
              case kCmdBeam: world->toggleBeam(); if (int mx, my; world->takeMouseWarp(mx, my)) { float wx = 0, wy = 0; if (scr->toWindow(mx, my, wx, wy)) SDL_WarpMouseInWindow(win, wx, wy); } break;                 // FUN_00460440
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
                if (front.graphics.resolution == 1 && front.graphics.screen.empty())  // (A316: not at other sizes)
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
                    net.refineryKeyWait = true;
                  }
                }
                break;
              case kCmdRadioScreen: {  // FUN_0045fd40: not in the capsule; DAT_005dbd40 |= 0x10 -> FUN_004795e0
                if (front.player.capsule || world->destroyed()) break;
                world->stopSounds();
                world->radioMut().cancel();  // the cockpit input ends with the screen (FUN_0041fb20)
                FrontEnd::RadioLink l;
                net.fillRadioLink(l);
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
          if (toLogical(ren, ev.motion.x, ev.motion.y, lx, ly, scr.get())) {
            front.mouseMove(lx, ly);
            if (world && front.state() == FrontEnd::State::World && !front.helpOpen()) world->setMouse(lx, ly);  // beam point
          }
          break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
          if (ev.button.button == SDL_BUTTON_LEFT && toLogical(ren, ev.button.x, ev.button.y, lx, ly, scr.get())) {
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
          if (ev.button.button == SDL_BUTTON_LEFT && toLogical(ren, ev.button.x, ev.button.y, lx, ly, scr.get())) front.release(lx, ly);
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
      if (auto c = front.takeServerChoice(); c && storeChoices) {  // A309
        std::string err;
        if (!install::setConfigValue(install::userConfigFile(), "Server", *c, &err)) std::fprintf(stderr, "%s\n", err.c_str());
      }
      if (front.takeFavoritesChanged() && storeChoices) {
        std::string all, err;
        for (const std::string& a : front.favorites) all += (all.empty() ? "" : ";") + a;
        if (!install::setConfigValue(install::userConfigFile(), "Favorites", all, &err)) std::fprintf(stderr, "%s\n", err.c_str());
      }
      if (front.takeNetRequest()) {
        if (storeChoices && sarac::net::validPlayerName(front.playerName))  // A309: the name of the last login
          install::setConfigValue(install::userConfigFile(), "Name", front.playerName);
        net.start();
      }
      if (front.takeScoresRequest()) {  // FUN_00479e40 -> FUN_004ac6c0: 0x23 to the server
        if (net.active()) net.send(sarac::net::encodeScoresRequest());
        else front.scoresReceived({});
      }
      if (net.active() && front.state() == FrontEnd::State::CodeName) net.leave();  // back at the login: leave the server
      if (net.active()) net.frame();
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
        const int own = net.online() ? world->ownRefineryNear() : -1;
        std::string nm = front.cameraAddName;
        while (!nm.empty() && (nm.front() == ' ' || nm.front() == '\t')) nm.erase(nm.begin());
        bool exists = false;
        for (const auto& c : front.player.cameras) exists = exists || c.name == nm;
        if (own >= 0 && !nm.empty() && !exists && net.netCamName.first < 0) {
          net.netCamName = {own, nm};
          net.send(sarac::net::encode(sarac::net::RefineryName{uint8_t(own), 0, nm.substr(0, 31)}));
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
        if (net.leaveCity() == OnlineSession::CityExit::Undocked) {  // clicked the dock in the city screen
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
          front.openScores(net.active() && net.entered(), {rows[0].kills, rows[0].downed, rows[0].crashes}, teams);
        } else if (front.dormantConfirmed) {  // GO_DORM.DLG "Ok": countdown
          front.dormantConfirmed = false;
          world->startDormant();
        } else if (world->dormantDone()) {  // countdown over: the session ends at sea
          const Vec3 p = world->subPos();
          front.endSessionDormant(p.x, p.y, p.z, world->subYaw(), world->tooDeepForDormant());
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          world->cancelDormant();
        } else if (net.refineryKeyWait && (front.player.capsule || world->destroyed())) {  // FUN_004776d0: +0x190 -> mode 1
          net.refineryKeyWait = false;
        } else if (net.refineryKeyWait && pricesReady()) {  // A245: the table arrived - FUN_00435070(FUN_00501220)
          net.refineryKeyWait = false;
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
          net.enteredCity(tc);  // own 0x01 code 3 as well
        } else if (const int c = world->dockableCity(); c >= 0) {  // docking sequence finished (DAT_006439c0 = 2)
          world->stopSounds();
          world->forceFeedbackOff();  // FUN_00472530 -> FUN_004c4720
          front.enterCity(c);
          // A276: Game_ExitWorld FUN_00472530 -> 0x01 exit code 3 with the city (+0x3CC); a towed one follows
          net.enteredCity(front.currentCitySel());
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
        } else if (net.refineryKeyWait) {  // A245: mode 0x20000002 - the frame FUN_004776d0 runs only the timers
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
          world->joystickFrame(joy.raw(), front.joyCalib,
                               {front.joyOpts.stick, front.joyOpts.rudder, front.joyOpts.throttle}, false);
          world->update(std::min(0.1f, float(nowT - last) / 1000.0f));
          if (int mx, my; world->takeMouseWarp(mx, my)) {  // FUN_00492070 SetMousePosition (beam on)
            float wx = 0, wy = 0;
            if (scr->toWindow(mx, my, wx, wy)) SDL_WarpMouseInWindow(win, wx, wy);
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
        prepareBackdrop(SDL_GetTicks());  // A319 / A320
        front.draw(fb);
        drawLogin();
        if (int sx, sy, sw, sh; world && front.seaWidgets() && !front.helpOpen() && front.sonarWidget(sx, sy, sw, sh))
          world->drawMiniSonarAt(fb.data(), sx, sy, sw, sh);
      }
    }
    if (world) {
      world->setForceFeedback(front.joyOpts.ff, joy.ffReady());  // DAT_0060f2d1 / DAT_0063a7d8
      joy.runForceFeedback(world->takeFfCmds());
    }
    if (!front.joyOpts.ff && joy.ffRunning()) joy.runForceFeedback({World::FfCmd{}});  // option switched off
    joy.setSpring(front.joyOpts.ff);  // FUN_0048d4b0 EDX: the spring belongs to the force-feedback device
    joy.rumbleTick(front.joyOpts.ff);  // own addition A184
    const uint64_t presentStart = SDL_GetTicks();  // DAT_00643d1c: FUN_00530780 (A173)
    scr->present(fb.px, sceneFrame ? sceneBuf.data() : nullptr, sceneW, sceneH, sceneBase);  // A314 / A317
    sceneFrame = false;
    if (seaFramePresent) drawMs = int(SDL_GetTicks() - presentStart);
    seaFramePresent = false;
  }
  front.save();
  net.shutdown();
  joy.close();
  music.stop();  // its SDL stream (Linux synth) before SDL_Quit: the destructor would free it after SDL_Quit
  if (audio) SDL_DestroyAudioStream(audio);
  scr.reset();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
