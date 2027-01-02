// The front end of opensarac: the App, the world picture with the HUD and the screens' own lines (app.h).
#include <ctime>
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "game/tick.h"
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

App::App(AppOptions o, std::unique_ptr<Vfs> v, OwnTexts t, screen::Size s)
    : AppOptions(std::move(o)), vfs(std::move(v)), ownTexts(std::move(t)), scrSize(s), front(*vfs), hudUi(*vfs) {
  // the image list of --viewer and --shot --asset (the members images / cur)
  for (const auto& n : vfs->list()) {
    const auto u = Vfs::normalize(n);
    const auto ext = u.substr(u.rfind('.') + 1);
    if (ext == "CCC" || ext == "CLZ" || ext == "BLZ" || ext == "RLE") images.push_back(n);
  }
  for (size_t i = 0; i < images.size(); ++i)
    if (Vfs::normalize(images[i]) == Vfs::normalize(shotAsset.empty() ? "DLG\\PODLO.CCC" : shotAsset)) cur = i;
  cheats.load(*vfs, front.catalog());
  // FUN_0054d670 draws the sonar labels (font 4 = SARAC8A, RESOURCE.RS$) into the sonar picture itself
  sonarTextRenderer = [this](std::vector<uint16_t>& buf, int w, int h, int x, int y, const std::string& t,
                                    uint16_t c, bool centred) {
    if (const Font* sf = hudUi.fontId(4)) sf->draw(buf.data(), w, h, centred ? x - sf->textWidth(t) / 2 : x, y, t, c);
  };
  front.refineryInfoFor = [this](int r) { return refineryInfo(r); };

  front.repairTowerInWorld = [this](int r, int t) { if (world) world->repairTower(r, t); };
  front.playerAtWar = [this](int c) { return world && world->atWar(world->homeSelId(), c); };
  front.repairUnitInWorld = [this](int r, int l) { if (world) world->repairUnit(r, l); };
  front.sellRefineryInWorld = [this](int r) { if (world) world->sellRefineryToCity(r, front.homeCity); };
  front.renderModel = [this](const std::string& m, double ms, int w, int h, std::vector<uint16_t>& px) {
    ensureWorld();
    world->renderModelPreview(m, ms, w, h, px);
  };
  front.navMarkers = [this](uint16_t* nfb, int ox, int oy, int mode, int sel, bool navSet, float nx, float nz) {
    if (world) world->drawNavMap(nfb, ox, oy, mode, sel, navSet, nx, nz);
  };
  front.preloadWorld = [this]() { ensureWorld(); };  // loading screen FUN_00474b00 -> FUN_00530f60
  front.renderCity = [this](int c, std::vector<uint16_t>& cfb, std::vector<uint8_t>& ids) {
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
}

void App::sceneSizeNow(int& W, int& H) {
  if (scr) scr->sceneSize(W, H);
  else W = scrSize.w, H = scrSize.h;
}

// FUN_0043a880: the same texts (and callback/kind) while the window is shown only extend the time (+0x42C);
// otherwise the window is refilled and, unless parameter 9 is set, WARNING sounds (at sea, DAT_005dbd44 == 0)
void App::showMsg(const std::string& m, uint64_t ms, bool silent) {
  const uint64_t now = SDL_GetTicks();
  const bool same = m == worldMsg && now - worldMsgT < worldMsgMs;
  if (!same && !silent && world) world->playMessageSound();
  worldMsg = m;
  worldMsgT = now;
  worldMsgMs = ms;
}

void App::showWorldMsg() {
  if (std::string m = world->popMessage(); !m.empty()) showMsg(m, uint64_t(world->messageMs()), world->messageSilent());
}

void App::ensureWorld() {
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
}

  // refinery screen data (FUN_00517520 owner city, FUN_00517550): own -> player, city -> city name
FrontEnd::RefineryInfo App::refineryInfo(int r) {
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
}

// A319 / A320: before the dialog is drawn - a scene behind it at the screen's size (sceneBuf, sceneBase) where its
// background is the rendered city or the login still; at 640x480 the login scene replaces the still directly
void App::prepareBackdrop(uint64_t ms) {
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
}

void App::drawWorld() {
  if (!world) createWorld();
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
  if (origHud) drawOnScreenHud();
  drawStatsLine();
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
}

// the world at the first sea frame, set up from the front end and the headless options
void App::createWorld() {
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
  // runs the world for the given time in whole 20 ms ticks (counted in integers: the same number on every machine)
  const auto simulateMs = [&](long long durationMs) {
    for (long long elapsedMs = 0; elapsedMs < durationMs; elapsedMs += kTickMs) world->update(kTickMs / 1000.0f);
  };
  const auto secondsToMs = [](float seconds) { return std::llround(double(seconds) * 1000.0); };
  if (shotDockDevice) {
    simulateMs(2100);  // switching on needs 2000 ms (FUN_004bef40)
    world->toggleDockingDevice();
    simulateMs(3200);
  }
  if (shotCapsule >= 0) {
    world->releaseCapsule();
    simulateMs(secondsToMs(shotCapsule));
  }
  if (shotDebris >= 0) {  // headless: police boat debris 40 m ahead, n ms later
    world->debugDebris("object\\maat\\police\\maat.ob", 4000);
    simulateMs(std::llround(shotDebris));
  }
  if (shotOrbit >= 0) {  // headless: hold orbit key n (0..5 = keys 1..6) for 1 s (F4 camera)
    world->setOrbitKey(shotOrbit, true);
    simulateMs(1000);
    world->setOrbitKey(shotOrbit, false);
  }
  if (!shotEffect.empty()) {
    const size_t comma = shotEffect.find(',');
    const float ms = comma == std::string::npos ? 0 : float(std::atof(shotEffect.c_str() + comma + 1));
    const Vec3 effectPos =
        world->subPos() + Vec3{std::sin(world->subYaw()) * 1500.0f, 0, std::cos(world->subYaw()) * 1500.0f};
    world->spawnEffect(shotEffect.substr(0, comma), effectPos);
    simulateMs(std::llround(ms));
  }
  if (shotMode > 0) world->setCockpitMode(shotMode);
  if (shotFire >= 0) {
    world->update(0.05f);
    world->fireKey();
    simulateMs(secondsToMs(shotFire));
  }
  if (simSeconds > 0) {  // headless test drive: full throttle for simSeconds
    world->subAction(SubAction::ThrottleUp, true);
    const long long frames = std::llround(double(simSeconds) * 30.0);  // 30 frames per second
    for (long long frame = 0; frame < frames; ++frame) world->update(1.0f / 30);
    world->subAction(SubAction::ThrottleUp, false);
  }
  else if (front.homeCity >= 1 && !havePose) world->placeAtCity(front.homeCity == 1 ? 3 : front.homeCity == 2 ? 0
                                                   : front.homeCity == 3 ? 1 : 2);
}

// the original on-screen display CABIN\ONSCREEN.GX$ (FUN_0043eb90 / FUN_0043f510), docs/gameplay/16_cockpit_hud_sonar.md
void App::drawOnScreenHud() {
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
    for (const HudElement& element : layoutOnScreen(hud, use, *hf, vx, vy, vw, vh))
      if (element.visible) drawHudElement(fb, hudUi, use, element, blinkPhase);
  }
}

// the statistics line (FUN_00530810) after the HUD (FUN_005327d0): font 1, white, at (0, 1) of the screen buffer
void App::drawStatsLine() {
  if (statsLine)  // FUN_00530810 after the HUD (FUN_005327d0): font 1, white, at (0, 1) of the screen buffer
    if (const Font* sf = hudUi.fontId(1)) {
      uint32_t sum = 0;
      for (uint32_t frameMs : frameTimes) sum += frameMs;
      sum = std::max<uint32_t>(1, sum);
      char line[160];
      if (simStart) simMs = int(SDL_GetTicks() - simStart);  // DAT_00643d18 = now - frame start (A173)
      if (world->view() == World::View::Cockpit) {  // cockpit shown (DAT_00602dc8): only the rate, "%3i"
        std::snprintf(line, sizeof line, "%3i", int(160000 / sum));
      } else {
        static const std::string fmt = [&] {  // "%3i %2id %2io %4ih %4id  (%5i, %5i)  v=%2i%s %s:%d%% %d"
          std::string text;
          char ch;
          for (uint32_t va = 0x5dbd9c; text.size() < 80 && vfs->readExe(va, &ch, 1) && ch; ++va) text += ch;
          return text;
        }();
        const Vec3 pos = world->subPos();
        // +0x218 / 100 height above ground, +0x214 / 100 depth (metres, DAT_0060f2dd = 0), x / z / 100, +0x154 * 36 /
        // 1000 km/h, texts 50 / 51, 100 - hull damage (FUN_004bfa90), DAT_00643c80 (never set: 0)
        std::snprintf(line, sizeof line, fmt.c_str(), int(160000 / sum), simMs, drawMs,
                      world->heightAboveGround() / 100, world->depth() / 100, int(pos.x) / 100, int(pos.z) / 100,
                      world->sub().speedInt() * 36 / 1000, front.catalog().text(50).c_str(),
                      front.catalog().text(51).c_str(), world->lifePercent(), 0);
      }
      hudUi.drawText(fb, *sf, 0, 1, line, 0xFFFF);
    }
}

// A303 (own): password prompt or the reason of a refused login on NET_ENT.DLG
// A309: CODENAME's server line (own texts) and the server prompt
void App::drawServer() {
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
}

void App::drawNotice() {
  if (noticeKey.empty() || SDL_GetTicks() > noticeUntil) return;
  if (const Font* f = hudUi.font(13)) {
    const std::string t = ownTexts.get(noticeKey);
    hudUi.drawText(fb, *f, 320 - f->textWidth(t) / 2, 462, t, 0x07E0);
  }
}

void App::drawLogin() {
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
}

}  // namespace sarac
