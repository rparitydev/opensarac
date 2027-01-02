// opensarac --shot: one picture of a front-end state or an asset, without a window (app.h).
#include <ctime>
#include <SDL3/SDL.h>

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

namespace sarac {

namespace {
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
}  // namespace

bool writeBmp(const std::string& path, const std::vector<uint16_t>& fb, int kW, int kH) {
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

// --event-track (headless, with --state world): every key with every modifier through onEvent at sea, one 20 ms step
// after each; prints a fingerprint of what the events changed (compared before and after moving the event code). The
// beam (it moves the window's mouse) and the screenshot key (it writes a file) are left out
int App::eventTrack() {
  ensureWorld();
  if (!netSession) netSession = std::make_unique<OnlineSession>(front, world, OnlineSession::Hooks{});
  uint64_t hash = 0xcbf29ce484222325ULL;
  auto fnv = [&](const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001b3ULL;
  };
  int events = 0;
  const SDL_Keymod kMods[] = {SDL_KMOD_NONE, SDL_KMOD_LSHIFT, SDL_KMOD_LCTRL, SDL_KMOD_LALT};
  for (const SDL_Keymod mod : kMods)
    for (int code = SDL_SCANCODE_A; code < SDL_SCANCODE_KP_HEXADECIMAL; ++code) {
      const auto scancode = SDL_Scancode(code);
      const int command = front.keymap.dispatch(dikCode(scancode), keyMods(mod));
      if (command == kCmdBeam || command == kCmdScreenshot) continue;
      for (const bool down : {true, false}) {
        SDL_Event ev{};
        ev.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        ev.key.scancode = scancode;
        ev.key.key = SDL_GetKeyFromScancode(scancode, mod, false);
        ev.key.mod = mod;
        ev.key.down = down;
        ev.key.timestamp = SDL_GetTicksNS();
        onEvent(ev);
        ++events;
      }
      if (front.state() == FrontEnd::State::World) world->update(0.02f);
      const Vec3 pos = world->subPos();
      const int64_t state[] = {int64_t(front.state()), int64_t(world->view()), world->cockpitMode(),
                               world->autopilotOn(), world->hasNavPoint(), world->radioTyping(), statsLine,
                               keyHelp.open, front.helpOpen(), front.graphics.size, front.graphics.ground,
                               front.graphics.objects, front.graphics.visual, front.graphics.lights,
                               front.graphics.explosions, front.audio.level[0], front.audio.level[1],
                               world->sub().throttlePercent(), int64_t(std::lround(pos.x)),
                               int64_t(std::lround(pos.y)), int64_t(std::lround(pos.z)), Terrain::quartering,
                               netSession->refineryKeyWait, int64_t(worldMsg.size())};
      fnv(&code, sizeof code);
      fnv(state, sizeof state);
      if (front.state() != FrontEnd::State::World) front.jumpTo(FrontEnd::State::World);
    }
  std::printf("eventTrack: %d events %016llx\n", events, (unsigned long long)hash);
  return 0;
}

// ---- headless screenshot ----
int App::shot() {
  g_worldClockStart = 0;  // reproducible pictures: the animals' path clock starts at 0 as in the self test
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
        world->privateChat().receive(3, 3, 0, "Bob", 0, {.dialogOpen = true, .atSea = true});
        front.radioPrivatePoll();
      }
      if (shotState == "radio-left") {  // CHAT_EPC: Bob left the private chat (FUN_004797e0)
        world->radioMut().enterPrivate(1001);
        world->privateChat().receive(3, 5, 1001, "", 0, {.dialogOpen = true, .atSea = true});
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
    if (shotEventTrack && it->second == FrontEnd::State::World) return eventTrack();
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
    } else if (shotState == "login-update" || shotState == "login-older") {  // A306: a server of another version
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

}  // namespace sarac
