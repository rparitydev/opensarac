// Self test: HUD, map, sonar, harvesting, torpedoes, mines, animals
#include "selftest/common.h"

#include "render/compose.h"

void runSea() {
  // On-screen display (CABIN\ONSCREEN.GX$, FUN_0043eb90 / FUN_0043f510): 28 elements, the "e" ones also in the capsule;
  // values: speed text 0, depth text = depth / 100, oxygen units, blinking minutes below 5
  if (section({"hud"})) {
    std::vector<HudElement> hud = loadOnScreen(*vfs);
    int texts = 0, scales = 0, caps = 0;
    for (const auto& e : hud) {
      texts += e.type == HudElement::Text;
      scales += e.type >= HudElement::HorzScale && e.type <= HudElement::RVertScale;
      caps += e.capsule;
    }
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.fillOnScreen(hud, 12, 34, 56);
    const bool vals = hud.size() == 28 && hud[0].value == "   0" &&
                      hud[5].label.find(std::to_string(world.depth() / 100)) != std::string::npos &&
                      hud[10].value == "12:34:56" &&
                      hud[14].value == std::to_string(LifeSupport().oxygenUnits(fe.player.ship)) &&
                      hud[15].pct == 100 && hud[22].pct == 100;
    // warning lamp (FUN_004c4960 / FUN_0043eab0): empty oxygen -> bit 8, blinking lamp (on and off within a second)
    const bool quiet = world.warningBits() == 0;
    for (int sl = 0; sl < int(fe.player.ship.slots().size()); ++sl)
      if (ShipSystems::Tank* t = fe.player.ship.tank(sl); t && t->kind == 0) t->fill = 0;
    bool seenOn = false, seenOff = false;
    for (int i = 0; i < 60; ++i) {
      world.update(0.02f);
      (world.warningLampOn() ? seenOn : seenOff) = true;
    }
    const bool lamp = quiet && (world.warningBits() & 8) && seenOn && seenOff;
    // sound (FUN_0043e940): state 2 -> ALARM at once (change) and then every 1000 ms
    const int a0 = world.warningSoundsStarted(0);
    for (int i = 0; i < 150; ++i) world.update(0.02f);  // 3 s
    const int alarms = world.warningSoundsStarted(0) - a0;
    // police torpedo within 30000 (x/z): bits 1 + 2 -> state 6, lamp steady
    world.debugPoliceTorpedo(Vec3{world.subPos().x + 5000, world.subPos().y, world.subPos().z});
    const int bitsT = world.warningBits();
    const bool torp = (bitsT & 3) == 3 && world.warningState() == 6 && world.warningLampOn();
    // active weapon lines 26 / 27 (FUN_0043f510): an upgraded light launcher -> 26 = "Ausgebaut" (338), 27 = the rest
    // "<class text> (<shots>)"; values empty
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") cargo::place(fe.player, it);
    const int wb = weapons::weaponBay(fe.player, fe.player.activeWeapon);
    if (wb >= 0) { cargo::sync(fe.player); fe.player.cargoUpgrades[size_t(cargo::anchorOf(fe.player, wb))] = 2; }
    world.fillOnScreen(hud, 12, 34, 56);
    std::string wname;
    for (const auto& l : world.weaponLines())
      if (l.active) wname = l.name;
    const std::string up = fe.catalog().text(338);
    const bool wline = !wname.empty() && hud[26].value.empty() && hud[27].value.empty() && hud[26].label == up &&
                       hud[27].label == wname.substr(up.size() + 1) + " (" +
                       std::to_string(weapons::ammo(fe.player, fe.catalog(), fe.player.activeWeapon)) + ")";
    // drawing (drawHudElement): RED_HORZ 100 % -> segments red / orange / yellow / green; VERT 50 % -> the top half
    // empty; compass pointer and the N tick at the centre; anglemeter pointer and a limit mark; roll line vertical
    Ui hui(*vfs);
    bool drawn = false;
    if (const Font* hf = hui.font(9)) {
      Framebuffer fb;
      auto px = [&](int x, int y) { return fb.px[size_t(y) * kScreenW + size_t(x)]; };
      HudElement r; r.type = HudElement::RHorzScale; r.x = 99; r.y = 77; r.w = 3; r.h = 7; r.n = 16; r.pct = 100;
      drawHudElement(fb, hui, *hf, r, false);
      const bool red = px(99, 77) == rgb565(255, 0, 0) && px(103, 77) == rgb565(255, 130, 0) &&
                       px(107, 77) == rgb565(255, 255, 0) && px(111, 77) == rgb565(0, 200, 0);
      HudElement v; v.type = HudElement::VertScale; v.x = 30; v.y = 200; v.w = 7; v.h = 3; v.n = 16; v.pct = 50;
      drawHudElement(fb, hui, *hf, v, false);
      const bool vert = px(30, 200) == rgb565(0, 100, 0) && px(30, 200 + 15 * 4) == rgb565(0, 200, 0) &&
                        px(30, 200 + 7 * 4) == rgb565(0, 100, 0) && px(30, 200 + 8 * 4) == rgb565(0, 200, 0);
      HudElement c; c.type = HudElement::Compass; c.x = 230; c.y = 80; c.w = 180; c.h = 16; c.angle = 0;
      drawHudElement(fb, hui, *hf, c, false);
      const int cx = 230 + 90;  // step 20, width 180
      const bool comp = px(cx, 98) == rgb565(255, 128, 0) && px(cx - 3, 101) == rgb565(255, 128, 0) &&
                        px(cx, 95) == rgb565(0, 200, 0) && px(cx, 88) == rgb565(0, 200, 0);
      HudElement a; a.type = HudElement::Anglemeter; a.x = 610; a.y = 141; a.w = 20; a.h = 100; a.angle = 0;
      a.marks[0] = -0x1000 * 10 / 45; a.marks[1] = 0x1000 * 10 / 45;
      drawHudElement(fb, hui, *hf, a, false);
      const bool ang = px(608, 191) == rgb565(255, 128, 0) && px(611, 173) == rgb565(200, 0, 0) &&  // +9 deg (910 * 360 >> 15)
                       px(611, 211) == rgb565(200, 0, 0) && px(610 + 5, 191) == rgb565(0, 150, 0);
      HudElement g; g.type = HudElement::GunHyroscope; g.x = 320; g.y = 195; g.w = 50; g.h = 40; g.angle = 0;
      drawHudElement(fb, hui, *hf, g, false);
      const bool gyro = px(320, 170) == rgb565(0, 200, 0) && px(320, 220) == rgb565(0, 200, 0) && px(320, 195) == 0 &&
                        px(295, 195) == rgb565(0, 200, 0) && px(310, 195) == 0;
      drawn = CK(red) && CK(vert) && CK(comp) && CK(ang) && CK(gyro);
    }
    // FUN_0043f4d0 layout in a smaller window (size 3: 64, 48, 512 x 384): "Geschw." Right 560,77 -> 512,109;
    // HorzScale 565 77 3 7 16 -> segments ((3+1) 512 + 256) / 640 - 1 = 2 wide at 452 + 64, height (7 384 + 240) / 480
    // = 6; full screen unchanged
    bool layout = false;
    {
      Ui lu(*vfs);
      const Font* f2 = lu.fontId(2);
      const Font* f3 = lu.fontId(3);
      if (f2 && f3) {
        const auto same = layoutOnScreen(hud, *f2, *f2, 0, 0, 640, 480);
        const auto small = layoutOnScreen(hud, *f3, *f2, 64, 48, 512, 384);
        const HudElement& t = small[0];
        const HudElement& s = small[1];
        layout = CK(same[0].x == 560) && CK(t.x == 512) && CK(t.y == 109) && CK(s.x == 516) && CK(s.w == 2) &&
                 CK(s.h == 6) && CK(f3->height == 8);
        std::printf("hud layout size 3: text %d,%d scale %d,%d %dx%d (font 3 h%d)\n", t.x, t.y, s.x, s.y, s.w, s.h,
                    f3->height);
      }
    }
    hudOk = CK(layout) && CK(texts == 16) && CK(scales == 8) && CK(caps == 11) && CK(vals) && CK(lamp) && CK(alarms >= 3 && alarms <= 4) &&
            CK(torp) && CK(wline) && CK(drawn);
    std::printf("hud: alarms in 3 s %d, police torpedo bits %d, weapon '%s' / '%s', drawing %d\n", alarms, bitsT,
                hud[26].label.c_str(), hud[27].label.c_str(), drawn);
    std::printf("on-screen display: %zu elements (%d texts, %d scales, %d capsule), values %d, warning lamp %d ('%s' '%s')\n",
                hud.size(), texts, scales, caps, vals, lamp, hud.size() > 5 ? hud[5].label.c_str() : "", hud.size() > 14 ? hud[14].value.c_str() : "");
  }
  // Agententreff (FUN_004e8ad0, offline): radio tab at start, tab image 39 -> participants, exit 46 -> city
  if (section({"meet"})) {
    FrontEnd fe(*vfs);
    fe.homeCity = 2;
    fe.enterCity(0);
    fe.openDepartment("DLG\\CHAT\\CHAT_CIT.DLG");
    auto find = [&](int id, int& fx, int& fy) {
      fx = fy = -1;
      for (int y = 0; y < 480 && fx < 0; y += 2)
        for (int x = 0; x < 640; x += 2)
          if (fe.debugHitAt(x, y) == id) { fx = x; fy = y; break; }
    };
    const int t0 = fe.agentMeet().tab();
    int px, py, ex, ey;
    find(39, px, py);
    if (px >= 0) fe.click(px, py);
    const int t1 = fe.agentMeet().tab();
    find(46, ex, ey);
    if (ex >= 0) fe.click(ex, ey);
    meetOk = CK(t0 == 0) && CK(t1 == 2) && CK(fe.state() == FrontEnd::State::City);
    std::printf("agents: tab %d -> %d, exit -> city %d\n", t0, t1, fe.state() == FrontEnd::State::City);
  }
  // Cockpit mode (FUN_005329a0): TAB cycles 1..5 with wrap, click on the mode buttons selects
  if (section({"mode"})) {
    TestWorld world(*vfs);
    world.setView(World::View::Cockpit);
    world.cycleCockpitMode(-1);
    const int a = world.cockpitMode();
    world.cycleCockpitMode(1);
    const int b = world.cockpitMode();
    const bool clicked = world.cockpitClick(30, 320 + 81 * 3 / 5 + 4);
    modeOk = CK(a == 5) && CK(b == 1) && CK(clicked) && CK(world.cockpitMode() == 4);
    std::printf("cockpit mode: %d %d click->%d\n", a, b, world.cockpitMode());
  }
  // A314: screen sizes, rectangles, the mouse, base, overlay and the composed picture (no game data)
  if (section({"screenSize"})) {
    using namespace sarac::screen;
    bool ok = CK(parse("640x480") && parse("640x480")->original()) && CK(parse("1920x1080") && parse("1920x1080")->w == 1920) &&
              CK(parse("window") && parse("window")->window && !parse("window")->original()) && CK(!parse("100x100")) &&
              CK(!parse("1920x")) && CK(!parse("x1080")) && CK(!parse("1920x1080x")) && CK(!parse("abc")) && CK(!parse("9000x4000"));
    ok = ok && CK(value(*parse("1280x720")) == "1280x720") && CK(value(*parse("640x480")).empty()) &&
         CK(value(*parse("window")) == "window") && CK(label(*parse("1920x1080")) == "1920X1080");
    {
      const auto l = parseList(" 1280x720,1600x900  bad, 640x480, window,1280x720,1920x1080");
      ok = ok && CK(l.size() == 3) && CK(l.size() == 3 && l[0].w == 1280 && l[1].h == 900 && l[2].w == 1920) &&
           CK(parseList(kOfferedSizes).size() == 4) && CK(parseList(kOfferedSizes)[0].w == 854);
    }
    ok = ok && CK((fit(1920, 1080, 640, 480) == Rect{240, 0, 1440, 1080})) && CK((fit(1280, 1024, 1280, 720) == Rect{0, 152, 1280, 720})) &&
         CK((uiRect({0, 0, 1280, 720}) == Rect{160, 0, 960, 720})) && CK((uiRect({0, 0, 1280, 1024}) == Rect{0, 32, 1280, 960})) &&
         CK((uiRect({0, 0, 640, 480}) == Rect{0, 0, 640, 480}));
    int lx = -1, ly = -1;
    ok = ok && CK(toUi({160, 0, 960, 720}, 160, 0, lx, ly) && lx == 0 && ly == 0) &&
         CK(toUi({160, 0, 960, 720}, 1119.9f, 719.9f, lx, ly) && lx == 639 && ly == 479) &&
         CK(toUi({160, 0, 960, 720}, 640, 360, lx, ly) && lx == 320 && ly == 240) && CK(!toUi({160, 0, 960, 720}, 100, 10, lx, ly));
    // a 1280x720 scene: a 2-pixel grid of colours by position
    const int W = 1280, H = 720;
    std::vector<uint16_t> scene(size_t(W) * H);
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) scene[size_t(y) * W + x] = uint16_t((x / 2) & 0x7FF) | uint16_t((y & 31) << 11);
    std::vector<uint16_t> fb(640 * 480), base;
    downscale(scene.data(), W, H, fb.data());
    base = fb;
    // the base samples the 4:3 middle (x 160..1119) at the pixel centres: fb x -> scene x 160 + (2x + 1) * 960 / 1280
    ok = ok && CK(fb[0] == scene[size_t(0) * W + 160]) && CK(fb[639] == scene[size_t(0) * W + 160 + (1279 * 960) / 1280]) &&
         CK(fb[size_t(479) * 640] == scene[size_t((959 * 720) / 960) * W + 160]);
    fb[size_t(100) * 640 + 200] ^= 0x1234;  // one changed pixel
    std::vector<uint32_t> argb(640 * 480);
    overlay(fb.data(), base.data(), argb.data());
    int opaque = 0;
    for (uint32_t v : argb) opaque += (v >> 24) == 0xFF;
    const uint16_t white = 0xFFFF;
    fb[size_t(100) * 640 + 200] = white;
    const auto out = compose(scene.data(), W, H, fb.data(), base.data());
    // the changed pixel covers its 1.5 x 1.5 block of the screen: x 160 + 200 * 1.5 = 460, y 150
    ok = ok && CK(opaque == 1) && CK((argb[size_t(100) * 640 + 200] >> 24) == 0xFF) && CK((argb[0] >> 24) == 0) &&
         CK(out.size() == scene.size()) && CK(out[size_t(150) * W + 460] == white) && CK(out[size_t(151) * W + 461] == white) &&
         CK(out[size_t(150) * W + 459] == scene[size_t(150) * W + 459]) && CK(out[size_t(10) * W + 10] == scene[size_t(10) * W + 10]);
    int changed = 0;
    for (size_t i = 0; i < out.size(); ++i) changed += out[i] != scene[i];
    ok = ok && CK(changed >= 2 && changed <= 4);
    screenSizeOk = ok;
    std::printf("screenSize: sizes, rectangles, mouse, base, overlay, compose (%d pixels) %s\n", changed, ok ? "ok" : "FAIL");
  }

  // A317: the blurred sides beside the 4:3 picture without a scene (no game data)
  if (section({"screenBorders"})) {
    using namespace sarac::screen;
    std::vector<uint16_t> fb(640 * 480, uint16_t(31 << 11));  // pure red
    std::vector<uint32_t> small(size_t(kBlurW) * kBlurH);
    blurred(fb.data(), small.data());
    const uint32_t red = 0xFF000000u | uint32_t(255 * kBlurDim / 256) << 16;
    bool ok = CK(std::all_of(small.begin(), small.end(), [&](uint32_t v) { return v == red; }));
    // left half white, right half black: the blur makes a soft step in the middle, darkened
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 640; ++x) fb[size_t(y) * 640 + x] = x < 320 ? 0xFFFF : 0;
    blurred(fb.data(), small.data());
    const auto g = [&](int x) { return int(small[size_t(24) * kBlurW + x] >> 8 & 255); };
    ok = ok && CK(g(0) == 255 * kBlurDim / 256) && CK(g(kBlurW - 1) == 0) && CK(g(kBlurW / 2 - 1) > g(kBlurW / 2)) &&
         CK(g(kBlurW / 2 - 1) < g(0)) && CK(g(kBlurW / 2) > 0);
    // the part of the small picture that covers a screen: 16:9 the full width, a band of rows; 5:4 the full height
    const FRect s169 = blurSource({0, 0, 1280, 720}), s54 = blurSource({0, 0, 1280, 1024});
    ok = ok && CK(s169.x == 0 && s169.w == kBlurW && std::abs(s169.h - 36.0f) < 0.01f && std::abs(s169.y - 6.0f) < 0.01f) &&
         CK(s54.y == 0 && s54.h == kBlurH && std::abs(s54.w - 60.0f) < 0.01f && std::abs(s54.x - 2.0f) < 0.01f);
    // the whole screen: the picture in the middle unchanged, the sides from the blurred picture (black without)
    const auto out = composeFlat(fb.data(), 1280, 720, small.data()), dark = composeFlat(fb.data(), 1280, 720, nullptr);
    int middle = 0;
    for (int y = 0; y < 720; ++y)
      for (int x = 160; x < 1120; ++x) middle += out[size_t(y) * 1280 + x] == fb[size_t(y * 480 / 720) * 640 + (x - 160) * 640 / 960];
    ok = ok && CK(middle == 960 * 720) && CK(out[size_t(360) * 1280] != 0) && CK(out[size_t(360) * 1280] != 0xFFFF) &&
         CK(out[size_t(360) * 1280 + 1279] == 0) && CK(dark[size_t(360) * 1280] == 0) &&
         CK(dark[size_t(360) * 1280 + 200] == 0xFFFF);
    // the mouse both ways
    float wx = 0, wy = 0;
    int lx = -1, ly = -1;
    fromUi({160, 0, 960, 720}, 639, 479, wx, wy);
    ok = ok && CK(toUi({160, 0, 960, 720}, wx, wy, lx, ly) && lx == 639 && ly == 479);
    fromUi({160, 0, 960, 720}, 320, 240, wx, wy);
    ok = ok && CK(toUi({160, 0, 960, 720}, wx, wy, lx, ly) && lx == 320 && ly == 240);
    screenBordersOk = ok;
    std::printf("screenBorders: blur, source, whole screen, mouse %s\n", ok ? "ok" : "FAIL");
  }

  // A318: the cabin goes on beside the 4:3 middle - only there, only where its edge is not a window, darkening outwards
  if (section({"cabinSides"})) {
    TestWorld world(*vfs);
    world.setPose(486, 318, 2500, 45, 0);
    world.setView(World::View::Cockpit);
    World::Graphics still;
    still.visualEffects = false;
    world.setGraphics(still);
    const int W = 1280, H = 720;
    std::vector<uint16_t> on(size_t(W) * H), off(size_t(W) * H), ext(size_t(W) * H), ext2(size_t(W) * H);
    world.drawScene(on.data(), W, H);
    world.setCabinSides(false);
    world.drawScene(off.data(), W, H);
    world.setCabinSides(true);
    int middleDiff = 0, rowsChanged = 0, darker = 0;
    for (int y = 0; y < H; ++y) {
      bool changed = false;
      for (int x = 0; x < W; ++x) {
        const bool d = on[size_t(y) * W + x] != off[size_t(y) * W + x];
        if (x >= 160 && x < 1120) middleDiff += d;
        else changed = changed || d;
      }
      if (changed) {
        ++rowsChanged;
        const uint16_t in = on[size_t(y) * W + 159], out = on[size_t(y) * W];
        darker += (in >> 5 & 63) >= (out >> 5 & 63);
      }
    }
    // row 360 (picture row 240): the cabin's edges are windows there
    bool row360 = true;
    for (int x = 0; x < W; ++x) row360 = row360 && on[size_t(360) * W + x] == off[size_t(360) * W + x];
    world.setView(World::View::External);
    world.drawScene(ext.data(), W, H);
    world.setCabinSides(false);
    world.drawScene(ext2.data(), W, H);
    std::printf("cabinSides: rows %d (darker outwards %d), middle changed %d, window row kept %d, outside view same %d\n",
                rowsChanged, darker, middleDiff, int(row360), int(ext == ext2));
    cabinSidesOk = CK(middleDiff == 0) && CK(rowsChanged > 200) && CK(rowsChanged < H) && CK(darker == rowsChanged) &&
                   CK(row360) && CK(ext == ext2);
  }

  // A319: the city view at other sizes - the 640x480 view in the middle of 854x480 (the projection of FUN_00545d20),
  // more city at the sides; a wider sea frame before does not change the 640x480 view (the rasterizer's size)
  if (section({"cityWide"})) {
    TestWorld world(*vfs);
    std::vector<uint16_t> a, b, c2, m1, m2;
    std::vector<uint8_t> ia, ib, ic;
    world.renderCityView(1, a, ia);  // Janus
    world.renderModelPreview("object\\deluxe\\red\\deluxe.ob", 0, 200, 150, m1);
    world.renderCityView(1, b, ib, 854, 480);
    {
      std::vector<uint16_t> sea(size_t(1280) * 720);
      world.setPose(486, 318, 2500, 45, 0);
      world.drawScene(sea.data(), 1280, 720);
    }
    world.renderCityView(1, c2, ic);
    world.renderModelPreview("object\\deluxe\\red\\deluxe.ob", 0, 200, 150, m2);
    int close = 0, ids = 0, sides = 0, objects = 0;
    auto alike = [](uint16_t p, uint16_t q) {
      return std::abs(int(p >> 11) - int(q >> 11)) <= 2 && std::abs(int((p >> 5) & 63) - int((q >> 5) & 63)) <= 4 &&
             std::abs(int(p & 31) - int(q & 31)) <= 2;
    };
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 640; ++x) {
        close += alike(a[size_t(y) * 640 + x], b[size_t(y) * 854 + x + 107]);
        ids += ia[size_t(y) * 640 + x] == ib[size_t(y) * 854 + x + 107];
        objects += ia[size_t(y) * 640 + x] != 0;
      }
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 107; ++x) sides += b[size_t(y) * 854 + x] != b[size_t(y) * 854];
    std::printf("cityWide: middle alike %d, ids %d / %d, objects %d, sides varied %d, after a wide frame same %d %d\n",
                close, ids, 640 * 480, objects, sides, int(a == c2 && ia == ic), int(m1 == m2));
    cityWideOk = CK(close >= 640 * 480 * 99 / 100) && CK(ids >= 640 * 480 * 99 / 100) && CK(objects > 20000) &&
                 CK(sides > 1000) && CK(a == c2) && CK(ia == ic) && CK(m1 == m2);
  }

  // A320: the login screens' live scene - ground and the SARAC, the same picture at the same time, moving over time
  if (section({"menuScene"})) {
    TestWorld world(*vfs);
    const int W = 1280, H = 720;
    constexpr uint16_t kWater = (41 >> 2) << 5 | (55 >> 3);  // the water colour of world_internal.h
    std::vector<uint16_t> a(size_t(W) * H), b(size_t(W) * H), c(size_t(W) * H);
    world.drawMenuScene(a.data(), W, H, 0);
    world.drawMenuScene(b.data(), W, H, 0);
    world.drawMenuScene(c.data(), W, H, 2000);
    int water = 0, moved = 0, groundRow = 0, middle = 0;
    for (size_t i = 0; i < a.size(); ++i) {
      water += a[i] == kWater;
      moved += a[i] != c[i];
    }
    for (int x = 0; x < W; ++x) groundRow += a[size_t(H - 1) * W + x] != kWater;
    for (int y = H * 3 / 8; y < H / 2; ++y)  // the SARAC between the texts and the buttons
      for (int x = W * 3 / 8; x < W * 5 / 8; ++x) middle += a[size_t(y) * W + x] != kWater;
    std::printf("menuScene: water %d / %d, bottom row ground %d, middle %d, same %d, moved after 2 s %d\n", water,
                W * H, groundRow, middle, int(a == b), moved);
    menuSceneOk = CK(a == b) && CK(water > W * H / 10) && CK(water < W * H * 3 / 4) && CK(groundRow == W) &&
                  CK(middle > (W / 4) * (H / 8) / 3) && CK(moved > 1000);
  }

  // A314: the scene at other sizes - Hor+ (854x480 shows the 640x480 view in its middle, more at the sides),
  // twice the height shows the same view finer; draw() is drawScene(640x480) + drawOverlays
  if (section({"wideScene"})) {
    TestWorld world(*vfs);
    world.setPose(486, 318, 2500, 45, 0);
    world.setView(World::View::External);
    World::Graphics still;
    still.visualEffects = false;
    still.lights = false;  // a light just left of 640x480 is left out there, but lights the middle of the wider scene
    world.setGraphics(still);
    std::vector<uint16_t> a(640 * 480), b(854 * 480), c(1280 * 960), d(640 * 480), e(640 * 480);
    world.drawScene(a.data(), 640, 480);
    world.drawScene(b.data(), 854, 480);
    world.drawScene(c.data(), 1280, 960);
    world.drawScene(d.data(), 640, 480);
    world.draw(e.data());
    std::vector<uint16_t> d2 = d;
    world.drawOverlays(d2.data());
    int same = 0, close = 0, near = 0, sides = 0;
    auto alike = [](uint16_t p, uint16_t q) {  // texels may differ a little: the spans' support points start at the edge
      return std::abs(int(p >> 11) - int(q >> 11)) <= 2 && std::abs(int((p >> 5) & 63) - int((q >> 5) & 63)) <= 4 &&
             std::abs(int(p & 31) - int(q & 31)) <= 2;
    };
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 640; ++x) {
        const uint16_t p = a[size_t(y) * 640 + x], q = b[size_t(y) * 854 + x + 107];
        same += p == q;
        close += alike(p, q);
        near += alike(p, c[size_t(2 * y) * 1280 + 2 * x]);
      }
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 107; ++x) sides += b[size_t(y) * 854 + x] != b[size_t(y) * 854];
    if (gVerbose) {  // where the middle differs (blocks of 80 x 60)
      for (int by = 0; by < 8; ++by) {
        for (int bx = 0; bx < 8; ++bx) {
          int n = 0;
          for (int y = by * 60; y < by * 60 + 60; ++y)
            for (int x = bx * 80; x < bx * 80 + 80; ++x) n += a[size_t(y) * 640 + x] != b[size_t(y) * 854 + x + 107];
          std::printf(" %4d", n);
        }
        std::printf("\n");
      }
    }
    std::printf("wideScene: middle of 854x480 equal %d alike %d / %d, 1280x960 alike %d, sides varied %d, repeat %d, "
                "draw %d\n", same, close, 640 * 480, near, sides, int(a == d), int(d2 == e));
    if (gVerbose)  // the cost of the sizes (ms per scene, informative)
      for (auto [tw, th] : {std::pair{640, 480}, {1280, 720}, {1920, 1080}, {2560, 1440}}) {
        std::vector<uint16_t> t(size_t(tw) * th);
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < 10; ++k) world.drawScene(t.data(), tw, th);
        std::printf("  %dx%d: %.1f ms\n", tw, th,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10);
      }
    wideSceneOk = CK(same >= 640 * 480 * 85 / 100) && CK(close >= 640 * 480 * 99 / 100) && CK(near >= 640 * 480 * 80 / 100) && CK(sides > 1000) && CK(a == d) &&
                  CK(d2 == e);
  }
  // Socrates "Karte": map section centred on the player with a red cross at the display centre
  if (section({"map"})) {
    TestWorld world(*vfs);
    world.setPose(486, 318, 2500, 45, 0);
    world.setView(World::View::Cockpit);
    world.setCockpitMode(2);
    World::Graphics still;
    still.visualEffects = false;  // (the floating particles drift between the two frames)
    world.setGraphics(still);
    std::vector<uint16_t> fb(640 * 480, 0);
    world.draw(fb.data());
    const uint16_t c = fb[(326 + 70) * 640 + 176 + 146];
    // home city (FUN_00443e40/FUN_00443ce0): blue 11x11 ellipse from the EXE cos table (extent +-4); green
    // (neutral) cities are not drawn at all
    world.setHomeCity("Gabriel", 2);
    std::vector<uint16_t> fb2(640 * 480, 0);
    world.draw(fb2.data());
    int n = 0, other = 0, x0 = 640, x1 = -1, y0 = 480, y1 = -1;
    for (int i = 0; i < 640 * 480; ++i)
      if (fb[size_t(i)] != fb2[size_t(i)]) {
        if (fb2[size_t(i)] != 0x001F) { ++other; continue; }
        ++n;
        x0 = std::min(x0, i % 640); x1 = std::max(x1, i % 640); y0 = std::min(y0, i / 640); y1 = std::max(y1, i / 640);
      }
    mapOk = CK(c == 0xF800) && CK(n >= 16) && CK(n <= 40) && CK(other == 0) && CK(x1 - x0 == 8) && CK(y1 - y0 == 8);
    std::printf("map: centre pixel %04x, home city ring %d px %dx%d (other %d)\n", c, n, x1 - x0 + 1, y1 - y0 + 1, other);
  }
  // Socrates "Info" with nothing captured (FUN_004407c0): the player's own data
  if (section({"playerInfo"})) {
    TestWorld world(*vfs);
    world.setPlayerName("Tester");
    world.setHomeCity("Gabriel", 2);
    const std::vector<std::string> l = world.playerInfoLines();
    playerInfoOk = CK(l.size() == 4) && CK(l[0] == "Tester") && CK(l[1].rfind("Gegenw", 0) == 0) &&
                   CK(l[2] ==
                      "B\xfc"
                      "rger von Gabriel     Gesammelte Punkte: 0") &&
                   CK(l[3].find(" zu werden") != std::string::npos) && CK(world.infoLines().size() == 4);
    std::printf("player info: %d (%s / %s)\n", playerInfoOk, l.size() > 2 ? l[2].c_str() : "", l.size() > 3 ? l[3].c_str() : "");
  }
  // Socrates "Ernte": price list of the home city per 100 units (Kava 1x1: buy 240/3, sell 144/3)
  if (section({"ernte"})) {
    TestWorld world(*vfs);
    const World::PriceList none = world.harvestPrices();
    world.setHomeCity("Gabriel");
    const World::PriceList pl = world.harvestPrices();
    int kavaSell = -1, kavaBuy = -1, headers = 0;
    for (const auto& r : pl.rows) {
      headers += r.header;
      if (r.name == "Kava") { kavaSell = r.sell; kavaBuy = r.buy; }
    }
    // layout FUN_00441e70 in the display (176,326 292x140): rows n with (F+2)n + F + 10 < H - F, cursor bar (0,200,0)
    // at (8, F+9) of width W-16, divider (0,100,0) at y F+6
    Ui hui(*vfs);
    Framebuffer fb;
    bool layout = false;
    int rowsDrawn = 0;
    if (const Font* f4 = hui.fontId(4)) {
      rowsDrawn = drawHarvestDisplay(fb, hui, *f4, world, 176, 326, 292, 140);
      const int F = f4->height;
      int expect = 0;
      while ((F + 2) * (expect + 1) + F + 10 < 140 - F) ++expect;
      auto px = [&](int x, int y) { return fb.px[size_t(326 + y) * kScreenW + size_t(176 + x)]; };
      const uint16_t green = uint16_t((200 >> 2) << 5), line = uint16_t((100 >> 2) << 5);
      layout = rowsDrawn == expect && px(8, F + 9) == green && px(292 - 9, F + 9) == green && px(7, F + 9) != green &&
               px(0, F + 6) == line && px(291, F + 6) == line;
    }
    ernteOk = CK(!none.home) && CK(none.title == cat.text(398)) && CK(pl.title == "Gabriel Stadtpreise ") && CK(headers == 5) &&
              CK(kavaSell == 80) && CK(kavaBuy == 48) && CK(pl.warning.empty()) && CK(layout);
    std::printf("ernte: '%s' rows=%zu kava %d/%d layout %d (%d rows)\n", pl.title.c_str(), pl.rows.size(), kavaSell,
                kavaBuy, layout, rowsDrawn);
  }
  // Sonar (FUN_0054d670): range/view cycles, red own-position cross at the picture centre, Ernte selection marks
  // matching resources (0,255,255); Ernte cursor wraps around the circular list.
  // fingerprint of the sonar display (--verbose): picture and labels of the cockpit sonar and of the second view for
  // every range and view, in a dialog widget too; compared before and after moving code, it must not change
  if (section({"sonarTrack"})) {
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(489, 330.5f, 600, 0.7f, 0);
    world.setNavPoint(world.subPos().x + 30000, world.subPos().z + 20000, 10);
    int stamped = 0;
    world.setSonarTextRenderer(
        [&](std::vector<uint16_t>& buf, int bw, int, int x, int y, const std::string& s, uint16_t c, bool) {
          ++stamped;
          if (x >= 0 && y >= 0 && size_t(y * bw + x) < buf.size()) buf[size_t(y * bw + x)] = uint16_t(c ^ s.size());
        });
    world.setView(World::View::Cockpit);
    std::vector<uint16_t> fb(640 * 480, 0);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t x) { h = (h ^ x) * 1099511628211ull; };
    auto region = [&](int x0, int y0, int rw, int rh) {
      for (int y = y0; y < y0 + rh; ++y)
        for (int x = x0; x < x0 + rw; ++x) mix(fb[size_t(y) * 640 + x]);
    };
    auto texts = [&](const std::vector<World::SonarText>& v) {
      for (const auto& t : v) {
        mix(uint64_t(t.x) * 1000 + uint64_t(t.y));
        for (char ch : t.text) mix(uint8_t(ch));
        mix(t.color);
        mix(t.centred);
      }
    };
    for (int r = 0; r < 3; ++r) {
      for (int v = 0; v < 4; ++v) {
        world.update(0.6f);
        std::fill(fb.begin(), fb.end(), 0);
        world.draw(fb.data());
        region(512, 302, 112, 94);
        texts(world.sonarTexts());
        world.drawMiniSonarAt(fb.data(), 535, 375, 100, 100);
        world.drawMiniSonarAt(fb.data(), 300, 200, 80, 60);
        region(535, 375, 100, 100);
        region(300, 200, 80, 60);
        texts(world.miniSonarTexts());
        mix(uint64_t(world.remoteOnSonar()));
        world.cycleSonarView();
      }
      world.cycleSonarRange();
    }
    std::printf("sonarTrack: range %d, relief %d, circles %d, stamped %d, %016llx\n", world.sonarRange(),
                world.sonarRelief(), world.sonarCircles(), stamped, (unsigned long long)h);
    sonarTrackOk = CK(stamped > 0) && CK(world.sonarRange() == 25000);
  }
  // fingerprint of the sprite effects (--verbose): explosion (both options), cloud, blood, a smoking and a bleeding
  // emitter, a rising one; 200 ticks of 20 ms through the world update; compared before and after moving code
  if (section({"spriteTrack"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    const Vec3 at = world.subPos() + Vec3{0, 0, 30000};
    world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at);
    world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at + Vec3{500, 0, 0},
                      {.frameMs = 200, .sizeCm = 300, .fixedFile = true});
    world.spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at + Vec3{0, 500, 0}, {.frameMs = 250, .sizeCm = 120});
    world.spawnEffect("OBJECT\\BLOOD\\BLOOD.BI", at + Vec3{0, 0, 500});
    if (auto* effect =
            world.spawnEffect("OBJECT\\EXPL\\BLEXPL.BI", at + Vec3{-500, 0, 0}, {.frameMs = 300, .sizeCm = 400}))
      effect->emit = decltype(effect->emit)::Bleed;
    if (auto* effect =
            world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at + Vec3{0, -500, 0}, {.frameMs = 400, .sizeCm = 200})) {
      effect->speed = 500;
      effect->maxSpeed = 1000;
      effect->inc = 7;
      effect->drift = {3, 0, -2};
    }
    const int n0 = world.effectsActive();
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    int most = 0;
    for (int t = 0; t < 200; ++t) {
      world.update(0.02f);
      most = std::max(most, world.effectsActive());
      for (const auto& d : world.debugEffects()) {
        mix(d.emit);
        mix(d.op);
        mix(d.size);
        mix(d.frameMs);
        mix(int64_t(d.y * 16));
        mix(d.animSize);
      }
      mix(-1);
    }
    std::printf("spriteTrack: %d at start, most %d, %d left, %016llx\n", n0, most, world.effectsActive(),
                (unsigned long long)h);
    spriteTrackOk = CK(n0 == 6) && CK(most > n0);
  }
  // fingerprint of the Ernte list (--verbose): 400 pseudo-random key events (row / group steps, held keys with world
  // ticks in and outside mode 5, window sizes); per event the window rows, the cursor and the selected row's name
  if (section({"harvestTrack"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixs = [&](const std::string& s) { for (char c : s) mix(c); mix(0); };
    uint32_t r = 7;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    const World::PriceList prices = world.harvestPrices();
    int rows = 5, steps = 0;
    for (int e = 0; e < 400; ++e) {
      const int op = rnd(8);
      if (op == 0) world.harvestStep(-1);
      else if (op == 1) world.harvestStep(1);
      else if (op == 2) world.harvestGroupStep(rnd(2) ? 1 : -1);
      else if (op == 3) rows = 1 + rnd(12);
      else if (op == 4 || op == 5) {
        const int dir = rnd(2) ? 1 : -1;
        world.setCockpitMode(op == 4 ? 5 : 1 + rnd(4));
        world.setHarvestHeld(dir, true);
        for (int t = 0, n = rnd(40); t < n; ++t) world.update(0.02f);
        world.setHarvestHeld(dir, false);
        world.update(0.02f);
      } else if (op == 6) world.setHarvestHeld(-1, false);
      const std::vector<int> win = world.harvestWindow(rows);
      for (int i : win) mix(i);
      mix(world.harvestCursor());
      if (!win.empty() && size_t(world.harvestCursor()) < win.size()) {
        const size_t row = size_t(win[size_t(world.harvestCursor())]);
        if (row < prices.rows.size()) mixs(prices.rows[row].name);
      }
      steps += !win.empty();
    }
    std::printf("harvestTrack: %zu rows, %d windows, cursor %d, %016llx\n", prices.rows.size(), steps,
                world.harvestCursor(), (unsigned long long)h);
    harvestTrackOk = CK(prices.rows.size() > 10) && CK(steps == 400);
  }
  // fingerprint of beam, single catch and "Ernte alles" (--verbose): beam on, mouse moves and Alt keys, beam points,
  // a single catch flying in, then "Ernte alles" until it ends; per tick the beam state, point, flyer and cargo
  if (section({"beamTrack"})) {
    TestWorld world(*vfs);
    std::vector<int> cargo(24, -1);
    world.setCargo(&cargo);
    world.setPose(489, 330.5f, 600, 0, 0);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixv = [&](const Vec3& v) { mix(int64_t(v.x * 16)); mix(int64_t(v.y * 16)); mix(int64_t(v.z * 16)); };
    auto state = [&]() {
      Vec3 q;
      mix(world.beamOn());
      mix(world.beamLocked());
      mix(world.beamTarget());
      mix(world.catching());
      mix(world.harvestAllOn());
      mix(int64_t(world.harvestAllList().size()));
      if (world.beamPoint(q)) mixv(q);
      if (world.flyerPos(q)) mixv(q);
      for (int c : cargo) mix(c);
    };
    int ticks = 0, caught = 0;
    Vec3 p;
    const bool found = world.nearestSpawn(p);
    if (found) {
      world.setView(World::View::Cockpit);
      world.toggleBeam();
      state();
      for (int k = 0; k < 4; ++k) {
        world.setBeamMoveHeld(k, true);
        for (int i = 0; i < 7; ++i) {
          world.update(0.02f);
          state();
        }
        world.setBeamMoveHeld(k, false);
      }
      for (int m = 0; m < 12; ++m) {
        world.setMouse(53 * m, 40 * m);
        world.update(0.02f);
        state();
      }
      world.debugAimBeam(p);
      world.harvest(false);
      for (; ticks < 400 && world.catching(); ++ticks) {
        world.update(0.02f);
        state();
      }
      world.harvest(true);
      state();
      for (int t = 0; t < 20000 && world.catching(); ++t, ++ticks) {
        world.update(0.02f);
        state();
      }
      for (int c : cargo) caught += c >= 0;
      mix(int64_t(std::hash<std::string>{}(world.popMessage())));
    }
    std::printf("beamTrack: %d ticks, %d caught, %016llx\n", ticks, caught, (unsigned long long)h);
    beamTrackOk = CK(found) && CK(caught >= 2);
  }
  if (section({"sonar"})) {
    TestWorld world(*vfs);
    int ranges[4];
    for (int& r : ranges) {
      r = world.sonarRange();
      world.cycleSonarRange();
    }
    bool views = true;
    const bool expRelief[4] = {true, false, false, true}, expCircles[4] = {false, true, false, true};
    for (int i = 0; i < 4; ++i) {
      world.cycleSonarView();
      views = views && world.sonarRelief() == expRelief[i] && world.sonarCircles() == expCircles[i];
    }
    // FUN_004bfab0: relief on -> noise / sensitivity 100 / 100 (x class percent), off -> 50 / 125; range * 500
    const World::Sensor senOn = world.sensorValues();
    const int rangeOn = world.sensorRange();
    world.cycleSonarView();
    world.cycleSonarView();  // relief on/circles off, then relief off
    const World::Sensor senOff = world.sensorValues();
    const int rangeOff = world.sensorRange();
    world.cycleSonarView();
    world.cycleSonarView();  // back to the start view
    const ShipClass& sc = world.shipClassData();
    const bool sensorOk = senOn.noise == sc.noisePercent && senOn.sensitivity == sc.sensitivityPercent &&
                          senOff.noise == sc.noisePercent * 50 / 100 &&
                          senOff.sensitivity == sc.sensitivityPercent * 125 / 100 &&
                          rangeOff == std::clamp(senOff.sensitivity, 25, 150) * 500 && world.sonarRelief();
    std::printf("sensor: relief on %d/%d range %d, off %d/%d range %d\n", senOn.noise, senOn.sensitivity, rangeOn,
                senOff.noise, senOff.sensitivity, rangeOff);
    views = views && sensorOk;
    world.setPose(489, 330.5f, 600, 0, 0);
    // FUN_0054d670: the labels are written into the picture (renderer gets picture coordinates)
    int stamped = 0, stampedOutside = 0;
    world.setSonarTextRenderer(
        [&](std::vector<uint16_t>& buf, int bw, int bh, int x, int y, const std::string&, uint16_t, bool) {
          ++stamped;
          if (x < -40 || y < -20 || x > bw || y > bh || buf.size() != size_t(bw) * size_t(bh)) ++stampedOutside;
        });
    Vec3 p;
    int marked = 0;
    uint16_t centre = 0;
    if (world.nearestSpawn(p)) {
      p.y += 300;
      world.teleportSub(p);
      world.setView(World::View::Cockpit);
      std::vector<uint16_t> fb(640 * 480, 0);
      for (int g = 0; g < 5 && marked == 0; ++g) {
        world.harvestGroupStep(1);  // header row selected -> whole group marked
        world.update(0.6f);
        world.draw(fb.data());
        centre = fb[(302 + 48) * 640 + 512 + 57];
        for (int y = 302; y < 302 + 94; ++y)
          for (int x = 512; x < 512 + 112; ++x) marked += fb[size_t(y) * 640 + x] == 0x07FF;
      }
    }
    (void)world.harvestWindow(5);
    for (int i = 0; i < 3; ++i) world.harvestStep(-1);  // cursor 1 -> 0, then the top wraps backwards
    const std::vector<int> win = world.harvestWindow(5);
    sonarOk = CK(ranges[0] == 25000) && CK(ranges[1] == 50000) && CK(ranges[2] == 100000) && CK(ranges[3] == 25000) &&
              CK(views) && CK(centre == 0xF800) && CK(marked > 0) && CK(world.harvestCursor() == 0) &&
              CK(!win.empty()) && CK(stamped > 0) && CK(stampedOutside == 0);
    std::printf("sonar labels stamped: %d (outside %d)\n", stamped, stampedOutside);
    std::printf("sonar: ranges %d/%d/%d/%d views %d centre %04x marked %d cursor %d top %d\n", ranges[0], ranges[1],
                ranges[2], ranges[3], views, centre, marked, world.harvestCursor(), win.empty() ? -1 : win[0]);
  }
  // Sonar blips (FUN_0054d670): an animal 40 m ahead is a yellow (255,255,0) dot; the autopilot target 150 m away is a
  // green cross with its distance "%6ld"
  if (section({"blip"})) {
    TestWorld world(*vfs);
    const auto& d = world.animalData();
    int target = -1;
    for (int i = 0; i < int(d.animals().size()) && target < 0; ++i)
      if (d.types()[size_t(d.animals()[size_t(i)].type)].trupIndex == 64) target = i;
    int yellow = 0;
    bool dist = false;
    if (target >= 0) {
      Vec3 a;
      world.animalPos(target, a);
      world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 4000), a.y - world.groundHeight(a.x, a.z - 4000),
                    0, 0);
      world.setNavPoint(a.x, a.z + 11000, 10);
      world.autopilotOff(0);
      world.setView(World::View::Cockpit);
      std::vector<uint16_t> fb(640 * 480, 0);
      world.update(0.6f);
      world.draw(fb.data());
      for (int y = 302; y < 302 + 94; ++y)
        for (int x = 512; x < 512 + 112; ++x) yellow += fb[size_t(y) * 640 + x] == 0xFFE0;
      for (const auto& t : world.sonarTexts())
        if (t.text.size() == 6 && t.text.find_first_not_of(" 0123456789") == std::string::npos) dist = true;
    }
    // second sonar view (F3, 100x100 at 535,375) in the forward view; F3 switches it off
    std::vector<uint16_t> fb2(640 * 480, 0x1234);
    world.setView(World::View::Forward);
    world.update(0.6f);
    world.draw(fb2.data());
    const bool miniOn = fb2[(375 + 51) * 640 + 535 + 51] == 0xF800;  // red centre cross
    world.toggleMiniSonar();
    world.draw(fb2.data());
    const bool miniOff = fb2[(375 + 51) * 640 + 535 + 51] != 0xF800;
    // Socrates "Info" without a beam target shows the target candidate (FUN_004407c0): Name / Gewicht / Entfernung
    world.toggleMiniSonar();
    for (int i = 0; i < 3; ++i) world.update(0.02f);
    const std::vector<std::string> info = world.infoLines();
    // weight = DAT_00648f84[carcass]+0x10 * q (Murmur: header "64 Object ... Meat 3 1 6 8", q 100 -> 800)
    // single (asm 0x441466..): "Tier", "Name: ..", weight, distance; school: "Fisch", name, "Menge: n",
    // "Gesamtgewicht: q*n kg", distance (A124)
    const bool single = info.size() == 4 && info[0] == "Tier" && info[1].rfind("Name: ", 0) == 0 && info[3].back() == 'm' &&
                        (info[1] != "Name: Murmur" || info[2].find(" 800 ") != std::string::npos);
    const bool school = info.size() == 5 && info[0] == "Fisch" && info[1].rfind("Name: ", 0) == 0 &&
                        info[2].rfind("Menge: ", 0) == 0 && info[3].rfind("Gesamtgewicht: ", 0) == 0 &&
                        info[3].size() > 3 && info[3].substr(info[3].size() - 3) == " kg" && info[4].back() == 'm';
    const bool infoT = single || school;
    blipOk = CK(target >= 0) && CK(yellow >= 2) && CK(dist) && CK(miniOn) && CK(miniOff) && CK(infoT);
    std::printf("sonar blips: animal pixels %d, autopilot distance %d, mini sonar on %d off %d, info '%s'\n", yellow, dist,
                miniOn, miniOff, info.size() < 4 ? "" : (info[0] + " / " + info[1] + " / " + info[2] + " / " + info.back()).c_str());
  }
  // Harvest: next to a spawned resource, beam on, H -> item in the cargo bay
  if (section({"harvest", "info"})) {
    TestWorld world(*vfs);
    std::vector<int> cargo(24, -1);
    world.setCargo(&cargo);
    world.setPose(489, 330.5f, 600, 0, 0);
    Vec3 p;
    if (world.nearestSpawn(p)) {
      world.toggleBeam();  // FUN_00534ba0: beam on, the mouse goes to the point (0, 4900)
      int wx = 0, wy = 0;
      const bool warp = world.takeMouseWarp(wx, wy) && wx == 320 && wy == 208;
      // Alt + Right held 400 ms (FUN_00537db0: +0x30 += ms / 2, 10 per 20-ms frame), then Alt + Up 40 ms (+0x38)
      world.setBeamMoveHeld(1, true);
      for (int i = 0; i < 20; ++i) world.update(0.02f);
      world.setBeamMoveHeld(1, false);
      world.setBeamMoveHeld(3, true);
      for (int i = 0; i < 2; ++i) world.update(0.02f);
      world.setBeamMoveHeld(3, false);
      int mx2 = 0, my2 = 0;
      // the point comes from the mouse again every step (FUN_00536850), so the rounding adds up as in the original
      int ex = 320, ey = 208;
      for (int i = 0; i < 22; ++i) {
        int u = (ex * 4000 + 320) / 639 - 2000, f = ((480 - ey - 1) * 6000 + 240) / 479 + 1500;
        if (i < 20) u += 10; else f += 10;
        ex = ((u + 2000) * 639 + 2000) / 4000;
        ey = 480 - ((f - 1500) * 479 + 3000) / 6000 - 1;
      }
      const bool beamMoved = world.takeMouseWarp(mx2, my2) && mx2 == ex && my2 == ey && ex > 340;
      std::printf("beam move: mouse %d,%d\n", mx2, my2);
      world.debugAimBeam(p);  // beam point on the resource (FUN_00536850, mouse)
      const auto info = world.infoLines();  // Socrates "Info": group, name, "<mass> kg"
      infoOk = CK(info.size() == 3) && CK(info[1] == "Ilmenit") && CK(info[2].find(" kg") != std::string::npos) && CK(beamMoved);
      std::printf("info: %s | %s | %s\n", info.size() > 0 ? info[0].c_str() : "-", info.size() > 1 ? info[1].c_str() : "-",
                  info.size() > 2 ? info[2].c_str() : "-");
      // FUN_00537230: rays (0,200,0) from (centre, centre + 15) to the square's corners, frame (200,250,200) with a
      // catchable object under the beam point
      {
        world.setView(World::View::Forward);
        std::vector<uint16_t> fb(640 * 480, 0);
        world.draw(fb.data());
        int rays = 0, frame = 0;
        for (uint16_t c : fb) { rays += c == 0x0640; frame += c == 0xCFD9; }
        const bool origin = fb[size_t(215) * 640 + 320] == 0x0640;  // centre (320, 200) + 15 in F5
        std::printf("beam graphics: ray pixels %d, frame pixels %d, origin %d\n", rays, frame, origin);
        infoOk = CK(infoOk) && CK(rays > 20) && CK(frame > 20) && CK(origin);
        world.setView(World::View::Cockpit);
      }
      // FUN_00536850: only the point under the mouse, only in the cabin views; FUN_00537e60(1, 1, 1): nothing there ->
      // only the BEEP, no message
      world.setMouse(0, 0);
      (void)world.popMessage();
      world.harvest(false);
      const bool missed = !world.catching() && world.popMessage().empty() && cargo[0] < 0;
      world.aimBeamAt(p);
      world.setView(World::View::External);
      world.harvest(false);
      const bool outside = !world.catching() && cargo[0] < 0;
      world.setView(World::View::Cockpit);
      world.harvest(false);
      Vec3 f0, f1;
      const bool started = world.flyerPos(f0) && cargo[0] < 0;  // FUN_0054d230: the object flies to the SARAC
      world.update(0.02f);
      const bool moved = world.flyerPos(f1) && f1.z < f0.z;  // towards SARAC + 200 forward - 200 up
      int ticks = 0;
      for (; ticks < 2000 && world.catching(); ++ticks) world.update(0.02f);
      std::string msg = world.popMessage();
      harvestOk = CK(started) && CK(moved) && CK(ticks > 20) && CK(msg.empty()) && CK(warp);
      Vec3 p2;
      // FUN_00537e60 classes 1, 2, 4..10: Metal (3) is not caught, minerals are
      const bool metal = !world.debugBeamCatchesKind("Metal") && world.debugBeamCatchesKind("Mineral");
      harvestOk = CK(harvestOk) && CK(cargo[0] >= 0) && CK(missed) && CK(outside) && CK(metal);
      // FUN_00535150 "Ernte alles": only at rest (140/141), else the objects in the beam field one after the other;
      // the end (FUN_005355a0) switches the beam off; the fire key meanwhile shows 576
      const Catalog& cat = world.catalogRef();
      world.debugSub().speed = 300;
      world.harvest(true);
      const bool moving = !world.harvestAllOn() && world.popMessage() == cat.text(140) + "\n" + cat.text(141);
      world.debugSub().speed = 0;
      int before = 0, after = 0;
      for (int c : cargo) before += c >= 0;
      world.harvest(true);
      const bool on = world.harvestAllOn() && world.beamOn();
      // DAT_00643b98 / cell lists both filled at the head: the last scanned cell (x, then z largest) first, inside a
      // cell the order of creation (type id, then count) - key = (cell * 256 + id) * 64 + k
      bool order = world.harvestAllList().size() > 1;
      const int tw = world.terrainWidth();
      for (size_t i = 1; i < world.harvestAllList().size(); ++i) {
        const long long a = world.harvestAllList()[i - 1], b = world.harvestAllList()[i];
        const long long ca = a >> 14, cb = b >> 14;
        const std::pair<long long, long long> pa{ca % tw, ca / tw}, pb{cb % tw, cb / tw};
        order = order && (pa > pb || (pa == pb && a < b));
      }
      std::printf("harvest all: %zu objects in the list, order %d\n", world.harvestAllList().size(), order);
      world.harvest(false);
      const bool busy = world.popMessage() == cat.text(576);
      int t2 = 0;
      for (; t2 < 20000 && world.catching(); ++t2) world.update(0.02f);
      for (int c : cargo) after += c >= 0;
      harvestOk =
          CK(harvestOk) && CK(moving) && CK(on) && CK(order) && CK(busy) && CK(after > before) && CK(!world.beamOn());
      // full cargo: FUN_00410310(.., 0, 1, 1) -> 203 / 204, nothing flies
      std::vector<int> full(24, 0);
      world.setCargo(&full);
      world.toggleBeam();
      bool aimed = false;
      if (Vec3 q; world.nearestSpawn(q)) aimed = world.debugAimBeam(q);
      world.harvest(false);
      const bool noRoom = !world.catching() && world.popMessage() == cat.text(203) + "\n" + cat.text(204);
      world.setCargo(&cargo);
      harvestOk = CK(harvestOk) && CK(aimed) && CK(world.beamOn()) && CK(noRoom);
      std::printf("harvest: all %d ticks, %d -> %d objects\n", t2, before, after);
      std::printf("harvest: %d ticks, bay0=%d\n", ticks, cargo[0]);
    }
  }
  // FUN_00536850 lock: the point jumps onto a catchable object (BEEP, +0x54), stays there while the SARAC moves (the
  // mouse follows, FUN_00536700), unlocks when the mouse moves 6 px; a left click (event type 1) catches it
  if (section({"beamLock"})) {
    TestWorld world(*vfs);
    std::vector<int> cargo(24, -1);
    world.setCargo(&cargo);
    world.setPose(489, 330.5f, 600, 0, 0);
    Vec3 p;
    if (world.nearestSpawn(p)) {
      world.debugAimBeam(p);
      world.toggleBeam();
      world.aimBeamAt(p);
      world.update(0.02f);
      const bool locked = world.beamLocked() && world.beamTarget();
      int mx = 0, my = 0;
      (void)world.takeMouseWarp(mx, my);
      world.setPose(world.worldToCellX(p.x + 300), world.worldToCellZ(p.z - 4000), 300, 0, 0);  // 3 m sideways
      world.update(0.02f);
      int nx = 0, ny = 0;
      const bool follows = world.beamLocked() && world.takeMouseWarp(nx, ny) && nx != mx;
      world.setMouse(nx, ny + 40);
      world.update(0.02f);
      const bool released = !world.beamLocked() || !world.beamTarget();
      world.setPose(world.worldToCellX(p.x), world.worldToCellZ(p.z - 4000), 300, 0, 0);
      world.aimBeamAt(p);
      world.update(0.02f);
      world.beamClick();
      world.update(0.02f);
      Vec3 fp;
      const bool clicked = world.flyerPos(fp);
      beamLockOk = CK(locked) && CK(follows) && CK(released) && CK(clicked);
      std::printf("beam lock: locked %d follows %d (mouse %d -> %d) released %d clicked %d\n", locked, follows, mx, nx,
                  released, clicked);
    }
  }
  // Torpedo (FUN_00555790 / FUN_005244d0): Space fires the active launcher (ammo 12 -> 11), 2 s cool-down, the
  // torpedo flies at up to 6000 cm/s and explodes after 25000 cm or on the ground
  if (section({"torp"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    const Catalog cat = loadCatalog(*vfs);
    for (const auto& it : cat.items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") cargo::place(pl, it);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(489, 330.5f, 600, 0, 0);
    world.update(0.1f);
    world.fireKey();
    const int n1 = world.torpedoCount(), a1 = weapons::ammo(pl, cat, 1);
    world.fireKey();  // within the cool-down
    const int a2 = weapons::ammo(pl, cat, 1);
    int flight = 0;
    int trail = -1;  // bubble trail: one cloud.bi (200 ms, size 70) every 100 ms = every 5th tick
    while (world.torpedoCount() > 0 && flight < 400) {
      world.update(0.02f);
      if (++flight == 20) {
        trail = 0;
        for (const auto& e : world.debugEffects()) trail += e.size == 70 && e.frameMs == 200 && e.emit == 0;
      }
    }
    torpOk = CK(n1 == 1) && CK(a1 == 11) && CK(a2 == 11) && CK(world.torpedoCount() == 0) && CK(flight > 20) &&
             CK(trail == 4);
    std::printf("torpedo: launched %d ammo %d/%d flight %d ticks (%.1f s), trail %d bubbles after 20 ticks\n", n1, a1, a2,
                flight, flight * 0.02, trail);
  }
  // Mines (FUN_00557170 / FUN_005579e0): a combat mine sinks, settles and becomes fixed 10 s later, then goes off next
  // to the waiting SARAC (detection 2000, full damage < 4000); a depth charge arms after 8 s
  if (section({"mines"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto run = [&](const char* kw, int& ticks, int& hullBefore, int& hullAfter, bool& fixedSeen) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      for (const auto& it : cat.items)
        if (it.keyword == kw) cargo::place(pl, it);
      world.setCargo(&pl.cargo);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setPose(489, 330.5f, 600, 0, 0);
      world.update(0.1f);
      hullBefore = pl.ship.hullPercent();
      world.fireKey();
      const bool dropped = world.mineCount() == 1;
      ticks = 0;
      fixedSeen = false;
      while (world.mineCount() > 0 && ticks < 3000) {
        world.update(0.02f);
        if (world.mineFixed(0)) fixedSeen = true;
        ++ticks;
      }
      hullAfter = pl.ship.hullPercent();
      return dropped && world.mineCount() == 0;
    };
    int t1, h1a, h1b, t2, h2a, h2b;
    bool f1, f2;
    const bool c = run("COMBAT_MINES_LAUNCHER", t1, h1a, h1b, f1);
    const bool dc = run("DEPTH_CHARGER_LAUNCHER", t2, h2a, h2b, f2);
    // savegame (A138): a sinking combat mine survives save + load into a new world, settles there and goes off
    bool kept = false;
    int keptTicks = 0;
    {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      for (const auto& it : cat.items)
        if (it.keyword == "COMBAT_MINES_LAUNCHER") cargo::place(pl, it);
      world.setCargo(&pl.cargo);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setPose(489, 330.5f, 600, 0, 0);
      world.update(0.1f);
      world.fireKey();
      for (int i = 0; i < 50; ++i) world.update(0.02f);
      SaveGame sg;
      sg.name = "minetest";
      sg.player = pl;
      const auto file = tmpDir() / "opensarac_mine.sav";
      auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
      std::filesystem::remove(file);
      if (rd && rd->player.mines.size() == 1 && pl.mines.size() == 1) {
        Player p2 = rd->player;
        p2.ship.load(*vfs);
        TestWorld w2(*vfs);
        w2.setCargo(&p2.cargo);
        w2.setPlayer(&p2);
        w2.setShip(&p2.ship);
        w2.setPose(489, 330.5f, 600, 0, 0);
        const bool there = w2.mineCount() == 1 && !w2.mineFixed(0);
        bool fixedSeen = false;
        while (w2.mineCount() > 0 && keptTicks < 3000) {
          w2.update(0.02f);
          if (w2.mineFixed(0)) fixedSeen = true;
          ++keptTicks;
        }
        kept = there && fixedSeen && w2.mineCount() == 0 && p2.mines.empty() &&
               std::abs(rd->player.mines[0].y - pl.mines[0].y) <= 1 && rd->player.mines[0].timer == pl.mines[0].timer;
      }
    }
    // FUN_005494d0 box gap: box x +-380, y -200..120, z -700..805, centre at 0 heading +z: a mine 2700 ahead hits the
    // front face (805) -> gap 1895 (< 2000), 2900 ahead -> 2095; 300 to the side inside -> 0; beside at x 2300 -> 1920
    Submarine gs;
    gs.pos = {0, 0, 0};
    gs.setBox(380, -380, 120, -200, 805, -700);
    gs.updateMatrix();
    const int g1 = gs.mineGap({0, 0, 2700}), g2 = gs.mineGap({0, 0, 2900}), g3 = gs.mineGap({300, 0, 0}),
              g4 = gs.mineGap({2300, 0, 0});
    std::printf("mine box gap: %d %d %d %d (want 1895 2095 0 1920)\n", g1, g2, g3, g4);
    const bool gapOk = g1 == 1895 && g2 == 2095 && g3 == 0 && g4 == 1920;
    minesOk = CK(gapOk) && CK(c) && CK(f1) && CK(t1 > 500) && CK(h1b > h1a) && CK(dc) && CK(!f2) && CK(t2 >= 400) && CK(t2 <= 401) && CK(h2b > h2a) && CK(kept);
    std::printf("mines in savegame: kept %d, went off after %d more ticks\n", kept, keptTicks);
    std::printf("mines: combat %d fixed %d after %d ticks hull %d->%d; depth %d after %d ticks hull %d->%d\n", c, f1, t1,
                h1a, h1b, dc, t2, h2a, h2b);
  }
  // Net (FUN_00557eb0 / FUN_00523630 / FUN_00523c00): package flies 5000 cm, the net opens (0.5 s + 4 s), is reeled in
  // to 300 cm and folds (3.5 s); while it exists the launcher does not fire (no ammo used)
  if (section({"net"})) {
    const Catalog cat = loadCatalog(*vfs);
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    for (const auto& it : cat.items)
      if (it.keyword == "NET_ARRAY_LAUNCHER") cargo::place(pl, it);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(489, 330.5f, 600, 0, 0);
    world.update(0.1f);
    world.fireKey();
    const int p0 = world.netPhase(), a0 = weapons::ammo(pl, cat, 1);
    int ticks = 0, firstOpen = -1, reel = -1;
    bool blocked = true;
    while (world.netPhase() != -2 && ticks < 2000) {
      world.update(0.02f);
      ++ticks;
      if (firstOpen < 0 && world.netPhase() == 1) firstOpen = ticks;
      if (reel < 0 && world.netPhase() == 2) reel = ticks;
      if (ticks == 150) {
        world.fireKey();
        blocked = weapons::ammo(pl, cat, 1) == a0;
      }  // after the 2 s cool-down
    }
    netOk = CK(p0 == -1) && CK(a0 == 2) && CK(blocked) && CK(firstOpen > 100) && CK(reel - firstOpen == 201) && CK(ticks > 600) && CK(ticks < 1100);
    std::printf("net: launched %d ammo %d blocked %d open at %d reel at %d gone after %d ticks\n", p0 == -1, a0, blocked,
                firstOpen, reel, ticks);
  }
  // Animals (ANIMAL_MANAGER): 12 types (6 Animal, 6 GroupAnimals) and 28 movements from OBJECT\ANIMALS\ANIMALS.TX$,
  // distribution over the 32 x 32 squares, path moves over time
  if (section({"animals"})) {
    Animals an;
    const bool loaded = an.load(*vfs);
    int groups = 0;
    for (const auto& ty : an.types()) groups += ty.group;
    const bool kealnock = loaded && an.types()[0].trupIndex == 60 && an.types()[0].maxDamageLevel == 150 &&
                          an.types()[0].attack && an.types()[0].damagePts == 50 && an.types()[0].minDepth == 30000 &&
                          an.types()[0].maxDepth == 200000 && an.types()[0].multiplySpeed == 2 &&
                          an.types()[0].probability == 8;
    TestWorld world(*vfs);
    const int total = world.animalCount();
    world.setPose(489, 330.5f, 600, 0, 0);
    const auto& d = world.animalData();
    float x0 = 0, y0 = 0, z0 = 0, yaw = 0, x1 = 0, y1 = 0, z1 = 0;
    bool moves = false;
    auto ground = [&world](float x, float z) { return world.groundHeight(x, z); };
    bool above = false;
    for (size_t k = 0; k < std::min<size_t>(20, d.animals().size()) && !moves; ++k) {  // some animal moves > 1 m
      d.position(d.animals()[k], 0, ground, x0, y0, z0, yaw);
      d.position(d.animals()[k], 10000, ground, x1, y1, z1, yaw);
      moves = std::hypot(x1 - x0, z1 - z0) > 100;
      above = y0 > world.groundHeight(x0, z0);
    }
    moves = moves && above;
    // FUN_0047ffe0: height over the ground = random in [b, min(a, square depth / 100 - 100)] metres (+0x10)
    bool heightsOk = !d.animals().empty();
    int hMax = 0;
    for (const auto& a : d.animals()) {
      const AnimalType& ty = d.types()[size_t(a.type)];
      heightsOk = heightsOk && a.height <= std::max(ty.deltaHeight, ty.deltaHeight2);
      hMax = std::max(hMax, a.height);
    }
    moves = moves && heightsOk && hMax > 100;
    // schools (FUN_00404e80 / FUN_00404da0 / FUN_00406ad0, A86/A124): one object, count in [min, max], member offsets
    // within +-D/2, members = position + frame * offset + the wave DistUp * cos1024(((t / DistUp) - 28 k) * 8) >> 11
    bool schools = false;
    int schoolCount = 0;
    for (const auto& a : d.animals()) {
      const AnimalType& ty = d.types()[size_t(a.type)];
      if (!ty.group) continue;
      ++schoolCount;
      bool ok = a.count >= ty.countMin && a.count <= std::max(ty.countMin, ty.countMax) && int(a.offsets.size()) == a.count;
      for (const auto& o : a.offsets)
        ok = ok && std::abs(o[0]) <= ty.distDir / 2 && std::abs(o[1]) <= ty.distUp / 2 && std::abs(o[2]) <= ty.distRight / 2;
      std::vector<Animals::Member> mem;
      float yy = 0, px = 0, py = 0, pz = 0, dd[3];
      const double t = 12345;
      d.members(a, t, ground, mem, yy);
      d.position(a, t, ground, px, py, pz, yy, dd);
      if (ok && !mem.empty() && ty.distUp > 0) {  // y = p.y + dir.y off0 + up'.y off1 (+ side.y = 0) + wave
        const double sl = std::sqrt(double(dd[2]) * dd[2] + double(dd[0]) * dd[0]);
        const double uy = sl > 0 ? (dd[2] * dd[2] / sl + dd[0] * dd[0] / sl) : 1;
        const int ang = int(((uint32_t(t) / uint32_t(ty.distUp)) - 0u) * 8u) & 0x3FF;
        const float wave = float(ty.distUp * fx::cos1024(ang) / 2048);
        ok = std::fabs(mem[0].y - (py + float(dd[1] * a.offsets[0][0] + uy * a.offsets[0][1]) + wave)) < 0.05f;
      }
      if (!ok) { schools = false; break; }
      schools = true;
    }
    // state 8 after a hit (FUN_00402f20): path time +0x46 + 3e up to 20 s, then +0x46 + 60000 + (e - 20000) / 2,
    // the clock again after 100 s
    bool fled = false;
    if (!d.animals().empty()) {
      Animal h = d.animals()[0];
      h.state = 8;
      h.t46 = 50000;
      fled = d.pathTime(h, 51000) == 53000 + h.phase && d.pathTime(h, 80000) == 50000 + 60000 + 5000 + h.phase &&
             d.pathTime(h, 150001) == 150001 + h.phase;
    }
    animalsOk = CK(loaded) && CK(an.types().size() == 12) && CK(groups == 6) && CK(an.movements().size() == 28) && CK(kealnock) &&
                CK(total > 1000) && CK(moves) && CK(schools) && CK(fled);
    std::printf("schools: %d objects ok %d; hit state 8 path time %d\n", schoolCount, schools, fled);
    std::printf("animals: types %zu (groups %d) movements %zu kealnock %d placed %d moves %d (%.0f m in 10 s)\n",
                an.types().size(), groups, an.movements().size(), kealnock, total, moves,
                std::hypot(x1 - x0, z1 - z0) / 100.0);
  }
  // Animal hits (FUN_00402870 / FUN_00402e50): a Turtill (MaxDamageLevel 60) dies after two light torpedoes (30 each,
  // not shredded: < 60 + 30) and leaves its carcass (TrupIndex 64) which the beam can harvest
  if (section({"hunt"})) {
    const Catalog cat = loadCatalog(*vfs);
    TestWorld world(*vfs);
    FrontEnd fe(*vfs);  // a new agent: oxygen for the ~35 s the pieces need to settle
    fe.newPlayer();
    Player& pl = fe.player;
    for (const auto& it : cat.items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") cargo::place(pl, it);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const auto& d = world.animalData();
    int target = -1;
    for (int i = 0; i < int(d.animals().size()) && target < 0; ++i)
      if (d.types()[size_t(d.animals()[size_t(i)].type)].trupIndex == 64) target = i;
    int shots = 0;
    for (int k = 0; k < 8 && target >= 0 && !d.animals()[size_t(target)].dead; ++k) {
      Vec3 a;
      world.animalPos(target, a);
      const float yaw = 0.0f;  // approach from the south, aim straight ahead
      const Vec3 sp{a.x, a.y, a.z - 1500};
      world.setPose(world.worldToCellX(sp.x), world.worldToCellZ(sp.z), sp.y - world.groundHeight(sp.x, sp.z), yaw, 0);
      world.update(0.02f);
      world.animalPos(target, a);
      world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 1500), a.y - world.groundHeight(a.x, a.z - 1500),
                    yaw, 0);
      world.fireKey();
      ++shots;
      for (int t2 = 0; t2 < 110; ++t2) world.update(0.02f);  // 2.2 s: flight + cool-down
    }
    const bool dead = target >= 0 && d.animals()[size_t(target)].dead && !d.animals()[size_t(target)].shredded;
    // FUN_00543750: the carcass falls apart into rand(6, 8) pieces (placement record "64 Object ... Meat 3 1 6 8"),
    // they fall, land and stay 5 s (meat class 60..69) before becoming harvestable ground objects (FUN_00543460)
    int landed = 0, pieces = world.debugPieces(&landed), ticks = 0;
    const int piecesAtDeath = pieces + world.carcassCount();
    // fingerprint (--verbose): per tick the pieces, landed ones, carcasses and blood clouds (op 2, 100 ms); then every
    // carcass place
    uint64_t fp = 1469598103934665603ull;
    auto fmix = [&](int64_t x) { fp = (fp ^ uint64_t(x)) * 1099511628211ull; };
    int clouds = 0;
    while (world.debugPieces() > 0 && ticks < 3000) {
      world.update(0.02f);
      ++ticks;
      int ld = 0;
      fmix(world.debugPieces(&ld));
      fmix(ld);
      fmix(world.carcassCount());
      for (const auto& e : world.debugEffects())
        if (e.op == 2 && e.frameMs == 100) { ++clouds; fmix(e.size); fmix(int64_t(e.y * 16)); }
    }
    for (int i = 0; i < world.carcassCount(); ++i) {
      Vec3 cp;
      world.carcassPos(i, cp);
      fmix(world.carcassItem(i));
      fmix(int64_t(cp.x * 16)); fmix(int64_t(cp.y * 16)); fmix(int64_t(cp.z * 16));
    }
    if (gVerbose) std::printf("piecesTrack: %d ticks, %d cloud frames, %016llx\n", ticks, clouds, (unsigned long long)fp);
    int meat = 0, first = -1;
    for (int i = 0; i < world.carcassCount(); ++i)
      if (world.carcassItem(i) == 64) {
        ++meat;
        if (first < 0) first = i;
      }
    const bool piecesOk = piecesAtDeath >= 6 && piecesAtDeath <= 8 && meat == piecesAtDeath && !world.destroyed();
    std::printf("carcass pieces: %d (%d still falling at the end of the hunt), on the ground after %d more ticks\n",
                piecesAtDeath, pieces, ticks);
    bool harvested = false;
    if (dead && piecesOk) {
      world.toggleBeam();
      Vec3 cp;
      world.carcassPos(first, cp);
      world.setPose(world.worldToCellX(cp.x), world.worldToCellZ(cp.z - 3000), 800, 0, 0);  // 30 m south of the piece
      world.update(0.02f);
      world.debugAimBeam(cp);
      world.harvest(true);
      for (int i = 0; i < 20000 && world.catching(); ++i) world.update(0.02f);
      for (int c : pl.cargo) if (c == 64) harvested = true;
    }
    // FUN_00549060: a cell leaving the visible list drops its change records -> the landed pieces are gone
    bool piecesGone = false;
    if (dead && piecesOk) {
      Vec3 cp;
      world.carcassPos(first < world.carcassCount() ? first : 0, cp);
      world.setPose(world.worldToCellX(cp.x) + 40, world.worldToCellZ(cp.z), 800, 0, 0);
      world.update(0.02f);
      int left = 0;
      for (int i = 0; i < world.carcassCount(); ++i) left += world.carcassItem(i) == 64;
      piecesGone = left == 0;
    }
    huntOk = CK(dead) && CK(piecesOk) && CK(harvested) && CK(piecesGone);
    std::printf("hunt: target %d dead %d after %d shots, carcasses %d, harvested %d\n", target, dead, shots,
                world.carcassCount(), harvested);
  }
  // Small fish registry TRN\SM_FISH.GX$ (FUN_00415380): ids 80..85 as fish goods; 151..153 have no data line
  if (section({"fish"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem *f80 = cat.find(80), *f85 = cat.find(85), *c151 = cat.find(151), *c152 = cat.find(152),
                      *c153 = cat.find(153);
    fishOk = CK(f80) && CK(f85) && CK(f80->kind == "SmallFish") && CK(f80->category == GoodsCategory::Fish) && CK(f80->icon == "rybka") &&
             CK(f80->price[0] == 26) && CK(f85->name == "Saarnet") && CK(c151) && CK(c151->noData) && CK(c152) && CK(c152->noData) &&
             CK(c152->kind == "RefinedMaterial") && CK(c153) && CK(c153->kind == "RefinedFood");
    std::printf("smallfish: 80 '%s' 85 '%s' 151..153 header-only %d\n", f80 ? f80->name.c_str() : "-",
                f85 ? f85->name.c_str() : "-", c151 && c152 && c153 && c151->noData);
  }
}
