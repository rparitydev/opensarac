#pragma once
// The SDL3 front end's state (opensarac): the command line, the game data, the front end and the world, the screen and
// the frame's buffers. main.cpp finds the game data and starts it; app_world.cpp draws the world picture and the HUD,
// app_shot.cpp renders one picture without a window (--shot), app_loop.cpp runs the window: events and frames.
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/image.h"
#include "core/own_texts.h"
#include "core/vfs.h"
#include "game/audio.h"
#include "game/cheats.h"
#include "game/flow.h"
#include "game/keyhelp.h"
#include "game/socrates.h"
#include "game/ui.h"
#include "game/world.h"
#include "online/session.h"
#include "platform/joystick_sdl.h"
#include "platform/music.h"
#include "platform/screen_sdl.h"
#include "render/compose.h"

namespace sarac {

constexpr int kW = kScreenW, kH = kScreenH;

// 24-bit BMP of a RGB565 picture (FUN_00485210)
bool writeBmp(const std::string& path, const std::vector<uint16_t>& fb, int kW = sarac::kScreenW, int kH = sarac::kScreenH);
void blitCentered(Framebuffer& fb, const Image& img);
// *DAT_00642824 (valid flag of the price table): the outpost / refinery departments wait for it (A245);
// offline always set (FUN_004aeb00)
bool pricesReady();

// The command line (and what follows from it: the stored server and name).
struct AppOptions {
  std::string dataArg;  // --data (the game directory: install::locate)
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
  bool shotEventTrack = false;  // --event-track (headless, --state world)
  int shotKeyHelp = 0;
  bool shotHelp = false;  // headless: F1 overview, page 1..3
  // the options; returns -1 to go on, else the exit code (--help, --version, errors)
  int parse(int argc, char** argv);
};

struct App : AppOptions {
  App(AppOptions o, std::unique_ptr<Vfs> v, OwnTexts t, screen::Size s);
  int shot();  // --shot: one picture into shotPath (app_shot.cpp)
  int eventTrack();  // --event-track: fingerprint of the sea key events (app_shot.cpp)
  // the parts of onEvent and frame (app_loop.cpp)
  void feedCheats(const SDL_Event& ev);
  void viewerKey(const SDL_Event& ev);
  bool seaEvent(SDL_Event& ev);
  void answerSeaQuestion(bool yes);
  void seaKey(const SDL_Event& ev);
  bool seaCommand(int cmd, World::View view, bool special);
  void dialogEvent(SDL_Event& ev);
  void frontEndRequests();
  void seaScreenTimer();
  void seaTransitions();
  void seaFrame();
  void dialogFrame();
  int run();   // the window (app_loop.cpp)

  std::unique_ptr<Vfs> vfs;
  OwnTexts ownTexts;  // the own on-screen texts in the edition's language (config/lang/<en|de>.cfg)
  std::vector<std::string> images;
  size_t cur = 0;
  Framebuffer fb;
  // A314: the screen size (--res, else Resolution in the user configuration); other sizes than 640x480 draw the scene
  // at that size and the 640x480 picture on top (render/compose.h)
  screen::Size scrSize;
  std::vector<uint16_t> sceneBuf, sceneBase;
  int sceneW = 640, sceneH = 480;
  bool sceneFrame = false;
  std::unique_ptr<SdlScreen> scr;
  // A319: the rendered city at the screen's size (its 640x480 picture is the dialog's background); A320: the login
  // screens' live scene and its 640x480 picture
  std::vector<uint16_t> cityWide, loginWide, loginBase;
  int cityWideW = 0, cityWideH = 0, loginW = 0, loginH = 0;
  uint64_t loginAt = 0;
  FrontEnd front;
  Ui hudUi;
  RadioCursor radioCursor;  // DAT_00603b7c / DAT_00603b80: radio cursors, flipped per drawing (drawRadioDisplay)
  std::unique_ptr<World> world;
  CheatWords cheats;  // FUN_004730e0 (docs/gameplay/17_input.md)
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
  World::SonarTextRenderer sonarTextRenderer;  // FUN_0054d670: sonar labels (font 4) into the sonar picture
  // A310: a short own notice on any screen (OnlineSession::Hooks::notice)
  std::string noticeKey;
  uint64_t noticeUntil = 0;
  // the window (app_loop.cpp)
  SDL_Window* win = nullptr;
  SDL_Renderer* ren = nullptr;
  bool blurSides = true;  // A317
  std::unique_ptr<Mixer> mixer;
  SDL_AudioStream* audio = nullptr;
  std::unique_ptr<Music> musicPlayer;
  SdlJoystick joy;
  std::vector<uint16_t> teleOld, teleNew;  // DAT_00643d08 / DAT_00643d0c
  int teleFade = 0;                        // DAT_00643d10
  uint64_t teleFadeAt = 0;                 // DAT_00643d14 + 100
  bool textInput = false;
  bool composedChars = false;  // WM_CHAR as SDL_EVENT_TEXT_INPUT (see run)
  std::unique_ptr<OnlineSession> netSession;
  std::string appliedScreen;
  bool running = true;

  // app_world.cpp
  void sceneSizeNow(int& W, int& H);
  void showMsg(const std::string& m, uint64_t ms, bool silent);
  void showWorldMsg();
  void ensureWorld();
  FrontEnd::RefineryInfo refineryInfo(int r);
  void prepareBackdrop(uint64_t ms);
  void drawWorld();
  // parts of drawWorld (app_world.cpp)
  void createWorld();
  void drawOnScreenHud();
  void drawStatsLine();
  void drawServer();
  void drawNotice();
  void drawLogin();
  // app_loop.cpp
  void applyScreen(const screen::Size& s);
  std::string musicFile(const char* name);
  void showAsset(size_t i);
  void onEvent(SDL_Event& ev);
  void frame();
};

}  // namespace sarac
