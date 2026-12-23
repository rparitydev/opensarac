// The window of opensarac: start, events, the frame and the end (app.h).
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
#include "platform/app.h"

namespace fs = std::filesystem;

namespace sarac {

namespace {
// Maps window coordinates to the 640x480 logical framebuffer (A314: through the screen in other sizes).
bool toLogical(SDL_Renderer* ren, float wx, float wy, int& lx, int& ly, const SdlScreen* scr) {
  if (scr) return scr->toUi(wx, wy, lx, ly);
  float x, y;
  if (!SDL_RenderCoordinatesFromWindow(ren, wx, wy, &x, &y)) return false;
  lx = int(x);
  ly = int(y);
  return true;
}
}  // namespace

// *DAT_00642824 (valid flag of the price table): the outpost / refinery departments wait for it (A245);
// offline always set (FUN_004aeb00)
bool pricesReady() { return sarac::economy().valid; }

int App::run() {
  // ---- interactive ----
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC)) {
    std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  const std::string windowTitle =
      std::string("OpenSARAC ") + OPENSARAC_VERSION + " - " + editionName(vfs->edition()) + " edition";
  const bool fixedSize = !scrSize.original() && !scrSize.window;  // A314: the window starts at the chosen size
  if (!SDL_CreateWindowAndRenderer(windowTitle.c_str(), fixedSize ? scrSize.w : kW * 2, fixedSize ? scrSize.h : kH * 2,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren)) {
    std::fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
    return 1;
  }
  // A317: the sides beside the 4:3 picture blurred, unless "Borders = black" in the user configuration
  blurSides = install::valueFromConfig(install::userConfigFile(), "Borders").value_or("blur") != "black";
  // A314 / A316: switch the screen size (at the start and when the graphics options choose another); 640x480 goes the
  // same way (A317: blurred sides in a wider window or in full screen)
  SDL_SetRenderLogicalPresentation(ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
  applyScreen(scrSize);
  SDL_SetRenderVSync(ren, 1);

  // Audio: SDL3 stream pulls stereo s16 from the software mixer.
  mixer = std::make_unique<Mixer>(*vfs, 44100);
  SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
  audio = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
      [](void* ud, SDL_AudioStream* st, int additional, int) {
        static std::vector<int16_t> buf;
        const int frames = additional / 4;
        if (frames <= 0) return;
        buf.resize(size_t(frames) * 2);
        static_cast<Mixer*>(ud)->mix(buf.data(), frames);
        SDL_PutAudioStreamData(st, buf.data(), frames * 4);
      },
      mixer.get());
  if (audio) SDL_ResumeAudioStreamDevice(audio);
  else std::fprintf(stderr, "audio disabled: %s\n", SDL_GetError());
  front.setMixer(mixer.get());
  currentMixer = mixer.get();
  if (char* pref = SDL_GetPrefPath("OpenSARAC", "OpenSARAC")) {  // macOS: ~/Library/Application Support/OpenSARAC/OpenSARAC/
    front.saveDir = fs::path(pref) / "agents";
    SDL_free(pref);
  }
  musicPlayer = std::make_unique<Music>();
  front.onMusicVolume = [this](float v) { musicPlayer->setVolume(v); };
  // joystick / gamepad and force feedback (platform/joystick_sdl.h)
  {
    const SdlJoystick::Caps c = joy.open();
    front.joyCaps.present = c.present;
    front.joyCaps.throttle = c.throttle;
    front.joyCaps.rudder = c.rudder;
    front.joyCaps.ff = c.ff;
  }
  front.loadOptions();  // <saveDir>/sarac.cfh (0x9B bytes of DAT_0060f288, FUN_00427390)
  if (viewer) showAsset(cur);

  // WM_CHAR of the original (FUN_00464880, event type 2): the composed character (dead keys, input methods). On a
  // desktop SDL delivers it as SDL_EVENT_TEXT_INPUT only while text input is on, so it stays on all the time there; the
  // key events still arrive as before (A188). With an on-screen keyboard (it would pop up) the key code of the layout.
  composedChars = !SDL_HasScreenKeyboardSupport();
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
  netSession = std::make_unique<OnlineSession>(front, world, std::move(netHooks));
  OnlineSession& net = *netSession;
  front.cityRadio = [this](FrontEnd::RadioLink& l) { return netSession->cityRadio(l); };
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
  appliedScreen = front.graphics.screen;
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
  running = true;
  while (running) {
    if (front.graphics.screen != appliedScreen) {  // A316: chosen in the graphics options (Abbrechen takes it back)
      appliedScreen = front.graphics.screen;
      if (const auto s = screen::parse(appliedScreen.empty() ? "640x480" : appliedScreen)) applyScreen(*s);
    }
    SDL_Event ev;
    joy.poll();
    front.joyRaw = joy.raw();
    front.calibFrame();
    while (SDL_PollEvent(&ev)) onEvent(ev);
    frame();
  }
  front.save();
  net.shutdown();
  joy.close();
  musicPlayer->stop();  // its SDL stream (Linux synth) before SDL_Quit: the destructor would free it after SDL_Quit
  if (audio) SDL_DestroyAudioStream(audio);
  scr.reset();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}

// A314 / A316: switch the screen size (at the start and when the graphics options choose another); 640x480 goes the
// same way (A317: blurred sides in a wider window or in full screen)
void App::applyScreen(const screen::Size& s) {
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
}

std::string App::musicFile(const char* name) {
  for (const auto& n : {std::string("SOUND/") + name, std::string("sound/") + name}) {
    std::error_code ec;
    if (fs::exists(vfs->gameDir() / n, ec)) return (vfs->gameDir() / n).string();
  }
  return std::string();
}

void App::showAsset(size_t i) {
  if (images.empty()) return;
  cur = i % images.size();
  auto d = vfs->read(images[cur]);
  auto img = d ? decodeImage(images[cur], *d) : std::nullopt;
  if (img) blitCentered(fb, *img);
  char title[256];
  std::snprintf(title, sizeof title, "OpenSARAC Viewer – [%zu/%zu] %s %dx%d", cur + 1, images.size(),
                images[cur].c_str(), img ? img->width : 0, img ? img->height : 0);
  SDL_SetWindowTitle(win, title);
}

// one event of the window (SDL_PollEvent)
void App::onEvent(SDL_Event& ev) {
  OnlineSession& net = *netSession;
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
    return;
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
    return;
  }
  if (front.state() == FrontEnd::State::World) {
    if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE && world && world->view() == World::View::Photo) {
      world->setView(World::View::Cockpit);  // leave the camera view
      return;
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
      if (ev.type == SDL_EVENT_KEY_UP || ev.key.repeat) return;
      const int hc = front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod));
      if (ev.key.key == SDLK_ESCAPE || ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER ||
          ev.key.scancode == SDL_SCANCODE_F12) {
        front.closeHelp();
        return;
      }
      if (seaDialogCommand(hc) != SeaDialogCmd::Now) return;
      front.closeHelp();  // the view command runs below
    }
    if (keyHelp.open && ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {  // FUN_00531580 with DAT_005dbd40 & 0x4000000
      const int hk = dikCode(ev.key.scancode);
      if (hk == 1) { keyHelp.open = false; return; }  // Esc: closed, the event is taken (FUN_0045b3c0)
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
        return;
      }
      bool taken = Radio::keyTaken(dikCode(ev.key.scancode), ev.type == SDL_EVENT_KEY_DOWN);
      if (ev.type == SDL_EVENT_KEY_DOWN) {
        if (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER) world->radioKey(0x0D), taken = true;
        else if (ev.key.key == SDLK_BACKSPACE) world->radioKey(8);
        else if (ev.key.key == SDLK_ESCAPE) world->radioKey(0x1B);
      }
      if (taken) return;
    }
    // command 71 "Exit (Ruhemodus-Bildschirm)" (FUN_0045fe20), Esc by default, from the key table
    const bool exitCmd = ev.type == SDL_EVENT_KEY_DOWN &&
                         front.keymap.dispatch(dikCode(ev.key.scancode), keyMods(ev.key.mod)) == kCmdExit;
    if (exitCmd && world && world->privateChat().cockpitQuestion()) {  // callback 0x41e910 with Esc: no
      world->privateChat().answer(false);
      worldMsg.clear();
      return;
    }
    if (exitCmd && world && world->sellQuestionOpen()) {
      answerQuestion(false);  // FUN_0045fe20: question open -> FUN_0043ab60(0x1B) -> callback(4)
      return;
    }
    if (exitCmd) {
      // key 71 FUN_0045fe20 -> DAT_00635188 -> FUN_00531580: dormant screen (mode 0x802) unless destroyed (+0x190),
      // also while the dormant mode runs (DAT_00643be4 != 3)
      if (world && world->destroyed()) return;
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
      return;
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
    if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_TEXT_INPUT) return;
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

// after the events: music, the front end's requests, the sea frame or the dialog, force feedback, the picture
void App::frame() {
  OnlineSession& net = *netSession;
  Music& music = *musicPlayer;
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

}  // namespace sarac
