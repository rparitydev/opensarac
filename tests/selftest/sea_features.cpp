// Self test: autopilot, teleporter, camera, lights, capsule, joystick, cheats, options
#include "core/math_constants.h"
#include "selftest/common.h"

void runSeaFeatures() {
  // Autopilot (FUN_004c3f90 / FUN_004c5830 / FUN_004c0fb0): without a nav point text 277; target 400 m away at 60 deg ->
  // turns, travels and switches off with text 397 near the target; a manual key switches it off (167)
  if (section({"autopilot"})) {
    bool overObstacle = false;
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);  // a SARAC with start tanks (without oxygen it would suffocate -> escape capsule)
    fa.newPlayer();
    fa.installStartTanks();
    Player& pl = fa.player;
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const Catalog cat = loadCatalog(*vfs);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.toggleAutopilot();
    const std::string noNav = world.popMessage();
    const Vec3 start = world.subPos();
    const float tx = start.x + 40000 * std::sin(1.047f), tz = start.z + 40000 * std::cos(1.047f);
    world.setNavPoint(tx, tz, 10);
    std::string arrived;
    float t = 0;
    for (; t < 400 && world.autopilotOn(); t += 0.02f) {
      world.update(0.02f);
      if (const std::string m = world.popMessage(); !m.empty()) arrived = m;
    }
    const Vec3 end = world.subPos();
    const float miss = std::hypot(end.x - tx, end.z - tz);
    const float aboveGround = (end.y - world.groundHeight(end.x, end.z)) / 100.0f;
    // FUN_004c3f20(2): the point is cleared (+0x308 = 0) -> on again without a point: 277; a new point turns it on
    const float wantY = world.groundHeight(tx, tz) + 1000;
    world.toggleAutopilot();
    const std::string cleared = world.popMessage();
    world.setNavPoint(tx + 20000, tz, 10);
    world.toggleAutopilot();  // off (167)
    world.popMessage();
    world.toggleAutopilot();  // the new point is kept: on again (278)
    const std::string again = world.popMessage();
    const int againMs = world.messageMs();
    world.subAction(SubAction::YawLeft, true);  // manual key -> off (167)
    world.subAction(SubAction::YawLeft, false);
    const std::string manual = world.popMessage();
    const int manualMs = world.messageMs();  // FUN_004c3ec0: 5000 ms
    // obstacles (FUN_0054b580 / FUN_004c2830): course straight across refinery 0 at 5 m above ground -> it climbs
    // over the building (top corners + 300 above the own lowest point) without touching it and arrives behind it
    {
      const Refinery& r0 = world.refineries().refineries[0];
      const float sx = float(r0.x), sz = float(r0.z) - 12000, ex = float(r0.x), ez = float(r0.z) + 12000;
      world.setPose(world.worldToCellX(sx), world.worldToCellZ(sz), 500, 0, 0);
      world.update(0.02f);
      world.setNavPoint(ex, ez, 10);
      bool touched = false;
      float maxY = -1e9f;
      float t2 = 0;
      for (; t2 < 400 && world.autopilotOn(); t2 += 0.02f) {
        world.update(0.02f);
        touched = touched || world.sub().blocked;
        maxY = std::max(maxY, world.subPos().y);
      }
      const Vec3 e2 = world.subPos();
      const auto mob = loadObject(*vfs, world.refineries().mainObject);
      const float topY = world.groundHeight(float(r0.x), float(r0.z)) + (mob ? float(mob->maxY - mob->minY) : 0.0f);
      overObstacle = mob && !touched && !world.autopilotOn() && std::hypot(e2.x - ex, e2.z - ez) < 2500 && maxY > topY;
      std::printf(
          "autopilot over refinery 0 (top %.0f m above its ground): touched %d, highest %.0f m, end miss %.0f cm, "
          "%.0f s, on %d\n",
          (topY - world.groundHeight(float(r0.x), float(r0.z))) / 100.0f, touched,
          (maxY - world.groundHeight(float(r0.x), float(r0.z))) / 100.0f, std::hypot(e2.x - ex, e2.z - ez), t2,
          world.autopilotOn());
    }
    // FUN_004788b0: leaving a refinery without owner -> 249 / 255 for 7000 ms
    std::string refLeave, refSold;
    int refLeaveMs = 0, refSoldMs = 0;
    float refBack = -1;  // FUN_004788b0: 1/10 of the forward row back (~102 cm), docking device retracted
    bool refDevice = true;
    float refSpeed = 0;
    {
      int free = -1;
      for (int k = 0; k < int(world.refineries().refineries.size()) && free < 0; ++k)
        if (world.refineries().refineries[size_t(k)].state == 0) free = k;
      if (free >= 0) {
        world.setDockingDevice(true);
        const Vec3 p0 = world.subPos();
        world.debugSub().speed = 123;  // FUN_004788b0 keeps +0x154
        world.undockRefinery(free);
        refSpeed = world.sub().speed;
        const Vec3 d = world.subPos() - p0;
        refBack = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        refDevice = world.dockingDevice();
        refLeave = world.popMessage();
        refLeaveMs = world.messageMs();
        world.sellRefineryToCity(free, 1);
        refSold = world.popMessage();
        refSoldMs = world.messageMs();
      }
    }
    // FUN_00518d50: sale question at sea when the effective level rises from 3 to 4 (kind 4, 10 s, Y / N / timeout)
    bool askOk = false;
    {
      auto& refs = world.refineries().refineries;
      int k = -1, home = 0;
      for (int i = 0; i < int(refs.size()) && k < 0; ++i)
        if (refs[size_t(i)].state == 0 && refs[size_t(i)].ownerMask) k = i;
      if (k >= 0) {
        Refinery& r = refs[size_t(k)];
        home = 1;
        while (!((r.ownerMask >> (home - 1)) & 1)) ++home;
        world.setHomeCity("", home);
        r.state = 1;
        const long long now = world.wallS();
        int lv = 0;
        for (auto& pl : r.places)
          if (!pl.torpedo) {
            pl.level = ++lv <= 5 ? lv : 0;
            pl.placedS = lv <= 3 ? now - 100000 : lv == 4 ? now - 5400 + 2 : now;  // level 4 ready in 2 s
          }
        world.noteRefineryLevel(k);
        world.popMessage();
        world.debugAdvanceWall(1);
        world.update(0.02f);
        const bool early = world.sellQuestionOpen();  // still level 3
        world.debugAdvanceWall(2);
        world.update(0.02f);
        const std::string q = world.popMessage();
        const int qMs = world.messageMs();
        const bool open = world.sellQuestionOpen();
        const int sold = world.answerSellQuestion(true);
        const std::string done = world.popMessage();
        const int doneMs = world.messageMs();
        // again with "N" and with the 10-s timeout
        for (auto& pl : r.places)
          if (!pl.torpedo && pl.level == 4) pl.placedS = world.wallS() - 5400 + 1;
        world.noteRefineryLevel(k);
        world.debugAdvanceWall(2);
        world.update(0.02f);
        world.popMessage();
        const bool open2 = world.sellQuestionOpen();
        const int no = world.answerSellQuestion(false);
        for (auto& pl : r.places)
          if (!pl.torpedo && pl.level == 4) pl.placedS = world.wallS() - 5400 + 1;
        world.noteRefineryLevel(k);
        world.debugAdvanceWall(2);
        world.update(0.02f);
        world.popMessage();
        const bool open3 = world.sellQuestionOpen();
        for (int i = 0; i < 520; ++i) world.update(0.02f);
        const bool expired = !world.sellQuestionOpen();
        char a[192];
        std::snprintf(a, sizeof a, cat.text(346).c_str(), r.name.c_str(), "");
        askOk = CK(!early) && CK(open) && CK(q.find(std::string(a).substr(0, 12)) == 0) &&
                CK(q.find(cat.text(30) + " / " + cat.text(31)) != std::string::npos) && CK(qMs == 10000) &&
                CK(sold == k) && CK(done.find(r.name) != std::string::npos) && CK(doneMs == 10000) && CK(open2) &&
                CK(no == -1) && CK(open3) && CK(expired);
        std::printf("sale question: '%s' -> %d '%s'\n", q.c_str(), sold, done.c_str());
        r.state = 0;
      }
    }
    const bool refMsgs = CK(askOk) && CK(refLeave == cat.text(249) + "\n" + cat.text(255)) && CK(refLeaveMs == 7000) &&
                         CK(refSold.empty()) &&  // the hub sale (FUN_00517ce0) shows no message; FUN_00512710 only for the sea question
                         CK(refBack > 99 && refBack < 106) && CK(!refDevice) &&
                         CK(refSpeed == 123);
    std::printf("refinery messages: '%s' %d ms / '%s' %d ms\n", refLeave.c_str(), refLeaveMs, refSold.c_str(), refSoldMs);
    autopilotOk = CK(refMsgs) && CK(noNav == cat.text(277)) && CK(!world.autopilotOn()) &&
                  CK(arrived.find(cat.text(397)) != std::string::npos) && CK(miss < 2500) &&
                  CK(again == cat.text(278)) && CK(manual == cat.text(167)) && CK(againMs == 3000) &&
                  CK(manualMs == 5000) && CK(cleared == cat.text(277)) && CK(std::fabs(end.y - wantY) <= 100) &&
                  CK(overObstacle);
    std::printf("autopilot: '%s', arrived after %.0f s, miss %.0f cm, %.1f m above ground (target height off by %.0f cm), "
                "'%s', '%s'\n", noNav.c_str(), t, miss, aboveGround, end.y - wantY, again.c_str(), manual.c_str());
  }
  // AUTOPILO.DLG (FUN_004d97d0): map click FUN_004a0d70, lines 29..33 (FUN_004d8940 / FUN_004d8e80), camera list
  // view FUN_004daf70 (button 8), "Ok" checks (height 4..max, depth question 0x21, city question 0x25, unchanged
  // point, silent running)
  if (section({"autopilotScreen"})) {
    TestWorld world(*vfs);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    FrontEnd fe(*vfs);
    const Catalog& cat = fe.catalog();
    auto base = [&] {
      FrontEnd::NavInfo n;
      n.playerX = world.subPos().x;
      n.playerY = world.subPos().y;
      n.playerZ = world.subPos().z;
      n.sea = world.seaLevel();
      n.ground = [&](float x, float z) { return world.groundHeight(x, z); };
      n.vFull = int(world.sub().throttleSpeed(100));
      return n;
    };
    FrontEnd::NavInfo n = base();
    fe.openNavigation(n);
    const bool opened = fe.debugText(36) == cat.text(68) && fe.debugText(26) == "20" && fe.debugText(31) == cat.text(63) &&
                        fe.debugHidden(35) && fe.debugHidden(29) && !fe.debugHidden(26);
    fe.click(300, 100 + 15);  // FUN_004a0d70: (75 * 0x400000) / 450, (125 * 0x400000) / 450
    const bool clickOk = fe.nav.navSet && fe.nav.navX == 699050.0f && fe.nav.navZ == 1165084.0f;
    const std::string l31 = fe.debugText(31), l32 = fe.debugText(32), l33 = fe.debugText(33);
    const bool lines = l31.find(cat.text(66)) != std::string::npos && l32.rfind(cat.text(64) + " ", 0) == 0 &&
                       l33.rfind(cat.text(65) + " ", 0) == 0 && l33.find(cat.text(69) + " ") != std::string::npos &&
                       l33.size() > cat.text(70).size() && l33.compare(l33.size() - cat.text(70).size(), std::string::npos, cat.text(70)) == 0;
    fe.click(505, 120);  // field 26
    fe.key(8); fe.key(8);
    fe.text("2");
    fe.click(567 + 5, 282 + 5);  // Ok: h < 4 -> 0x17
    const bool low = fe.debugNavMsg() == 0x17;
    fe.click(567 + 5, 282 + 5);
    // a city rectangle across the way -> question 0x25 with the name; Ok there -> autopilot on
    FrontEnd::NavInfo nc = base();
    const int mx = int((nc.playerX + 699050.0f) / 2), mz = int((nc.playerZ + 1165084.0f) / 2);
    nc.cityRects.push_back({mx - 10000, mz - 10000, 20000, 20000, "Testheim"});
    fe.openNavigation(nc);
    fe.click(300, 100 + 15);
    fe.click(567 + 5, 282 + 5);
    bool cityAsked = false;
    for (int i = 0; i < 3 && fe.debugNavMsg() != 0; ++i) {
      if (fe.debugNavMsg() == 0x25 && fe.debugNavMsgText(0x27).find("Testheim") != std::string::npos) cityAsked = true;
      fe.click(567 + 5, 282 + 5);
    }
    const bool cityOk = cityAsked && fe.navConfirmed && fe.nav.height == 20 && fe.state() == FrontEnd::State::World;
    fe.navConfirmed = false;
    // running autopilot, same point and height -> "Ok" closes without restarting
    FrontEnd::NavInfo nu = base();
    nu.worldNavSet = true; nu.worldNavX = 699050.0f; nu.worldNavZ = 1165084.0f; nu.worldHeight = 20; nu.autopilotOn = true;
    fe.openNavigation(nu);
    const bool onLine = fe.debugText(36) == cat.text(67);
    fe.click(567 + 5, 282 + 5);
    const bool unchanged = onLine && !fe.navConfirmed && fe.state() == FrontEnd::State::World;
    // silent running: OK box 118 / 125
    FrontEnd::NavInfo ns = base();
    ns.silent = true;
    fe.openNavigation(ns);
    fe.click(567 + 5, 282 + 5);
    const bool silent = fe.okBox() == cat.text(118) + "\n" + cat.text(125);
    fe.key(13);
    // button 8: no photos -> message 0x14; with a photo the list view, a map click closes it again
    FrontEnd::NavInfo nl = base();
    fe.openNavigation(nl);
    fe.click(456 + 5, 282 + 5);
    const bool noPhotos = fe.debugNavMsg() == 0x14;
    fe.click(567 + 5, 282 + 5);
    Player::Camera cam;
    cam.name = "Riff";
    nl.cameras = {cam};
    fe.openNavigation(nl);
    fe.setCameras(nl.cameras);
    fe.click(456 + 5, 282 + 5);
    const bool listOn = !fe.debugHidden(35);
    fe.click(300, 100 + 15);
    const bool listOff = listOn && fe.debugHidden(35) && !fe.debugHidden(26);
    autopilotScreenOk = CK(opened) && CK(clickOk) && CK(lines) && CK(low) && CK(cityOk) && CK(unchanged) && CK(silent) &&
                        CK(noPhotos) && CK(listOff);
    std::printf("autopilot screen: '%s' / '%s' / '%s'\n", l31.c_str(), l32.c_str(), l33.c_str());
  }
  // Teleporter (FUN_004c00e0 / FUN_004211a0 / FUN_004db770): 4 cities x 8 pads; entering a pad (< 1000 cm) fires once;
  // text box scroller (FUN_0055ef30 / FUN_0055fd90 / FUN_0055f990) on the TELEPORT photo list 34 (3 rows, gap 5,
  // DLG\arrowu/arrowd/slide, timer 200 ms): right of the box, value = first line + 1, arrows step at once and repeat
  // on the timer, the track pages on the timer towards the mouse, the slider is dragged
  if (section({"scroller"})) {
    FrontEnd fe(*vfs);
    FrontEnd::NavInfo n;
    n.teleport = true;
    for (int i = 0; i < 12; ++i) n.cameras.push_back({"cam" + std::to_string(i)});
    fe.openNavigation(n);
    fe.setCameras(n.cameras);
    auto sb = fe.debugScrollBar(34);
    int bx = 0, by = 0, bw = 0, bh = 0;
    fe.debugWidgetRect(34, bx, by, bw, bh);
    bool geo = sb && sb->x == bx + bw && sb->y == by && sb->hi == 10 && sb->val == 1 && sb->up && sb->down && sb->thumb &&
               sb->periodMs == 200 && sb->page == 5;
    bool arrows = false, repeat = false, track = false, drag = false, drawn = false;
    if (geo) {
      Framebuffer fb;
      fe.draw(fb);
      drawn = fb.px[size_t(sb->trackY() + sb->thumbCentre()) * 640 + sb->x + sb->width() / 2] != 0;
      const int dx = sb->x + 2, dy = sb->y + sb->len - 2;
      fe.click(dx, dy);  // down arrow: +1
      fe.click(dx, dy);
      arrows = fe.debugScrollBar(34)->val == 3 && fe.debugLines(34).size() == 12;
      fe.update(1000);
      fe.pressAt(dx, dy);  // +1 at once, +1 per 200 ms tick
      fe.update(1100);
      fe.update(1200);
      fe.update(1400);
      fe.release(dx, dy);
      fe.update(1600);
      repeat = fe.debugScrollBar(34)->val == 6;
      fe.click(dx, sb->y + 2);  // up arrow
      fe.click(dx, sb->y + 2);
      fe.click(dx, sb->y + 2);
      fe.click(dx, sb->y + 2);
      fe.click(dx, sb->y + 2);
      sb = fe.debugScrollBar(34);
      const int below = sb->trackY() + sb->trackLen() - 1;  // track below the slider: nothing at the press
      fe.update(2000);
      fe.mouseMove(dx, below);
      fe.pressAt(dx, below);
      const bool none = fe.debugScrollBar(34)->val == 1;
      fe.update(2200);  // page 5 -> 6
      const int v1 = fe.debugScrollBar(34)->val;
      fe.update(2400);  // towards the mouse: clamped to the value there (10)
      fe.release(dx, below);
      track = none && v1 == 6 && fe.debugScrollBar(34)->val == 10;
      sb = fe.debugScrollBar(34);
      const int ty = sb->trackY() + sb->thumbCentre();
      fe.pressAt(dx, ty);
      fe.mouseMove(dx, sb->trackY());
      const int mid = fe.debugScrollBar(34)->val;
      fe.release(dx, sb->trackY());
      drag = mid == 1 && fe.debugScrollBar(34)->val == 1;
      fe.pressAt(dx, sb->trackY() + 2);
      fe.mouseMove(dx, sb->trackY() + sb->trackLen());
      fe.release(10, 10);  // released outside: the value from before the drag
      drag = drag && fe.debugScrollBar(34)->val == 1;
      // released over a track while dragging: the track's 0x1B keeps the drag, the broadcast (2, 0) of the release
      // ends it with the value from before the drag (FUN_0055f990)
      sb = fe.debugScrollBar(34);
      fe.pressAt(dx, sb->trackY() + sb->thumbCentre());
      fe.mouseMove(dx, sb->trackY() + 2);  // the thumb at the top
      int ry = -1;
      sb = fe.debugScrollBar(34);
      for (int y = sb->trackY() + sb->trackLen() - 1; y > sb->trackY() && ry < 0; --y)
        if (sb->partAt(dx, y) == Ui::ScrollBar::Below) ry = y;
      fe.mouseMove(dx, sb->trackY() + sb->trackLen() / 2);  // dragged to the middle ...
      const int midVal = fe.debugScrollBar(34)->val;
      sb = fe.debugScrollBar(34);
      ry = -1;
      for (int y = sb->trackY() + sb->trackLen() - 1; y > sb->trackY() && ry < 0; --y)
        if (sb->partAt(dx, y) == Ui::ScrollBar::Below) ry = y;
      fe.release(dx, ry);  // ... and released over the track below the thumb
      std::printf("scroller: dragged to %d, released over the track (y %d) -> %d\n", midVal, ry, fe.debugScrollBar(34)->val);
      drag = drag && ry >= 0 && midVal > 1 && fe.debugScrollBar(34)->val == 1;
    }
    std::printf("scroller: geometry %d drawn %d arrows %d repeat %d track %d drag %d\n", geo, drawn, arrows, repeat,
                track, drag);
    scrollOk = CK(geo) && CK(drawn) && CK(arrows) && CK(repeat) && CK(track) && CK(drag);
  }
  // TELEPORT.DLG: height < 4 m corrected, cost = distance(m) / 10, teleport to ground + height
  if (section({"teleport"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const auto& pads = world.teleportPads();
    int first = -2, second = -2;
    if (!pads.empty()) {
      const Vec3 p = pads[0];
      world.setPose(world.worldToCellX(p.x), world.worldToCellZ(p.z), p.y - world.groundHeight(p.x, p.z), 0, 0);
      first = world.teleportPadEntered();
      second = world.teleportPadEntered();
    }
    FrontEnd fe(*vfs);
    fe.player.credits = 1000;
    FrontEnd::NavInfo n;
    n.teleport = true;
    n.playerX = world.subPos().x;
    n.playerZ = world.subPos().z;
    fe.openNavigation(n);
    int mx, my;
    FrontEnd::worldToMap(n.playerX + 200000, n.playerZ, mx, my);  // ~2 km east
    fe.click(mx, my + 15);
    const float cost = std::sqrt((fe.nav.navX - n.playerX) * (fe.nav.navX - n.playerX) + (fe.nav.navZ - n.playerZ) * (fe.nav.navZ - n.playerZ));
    const int expect = int(cost / 100) / 10;
    // FUN_004d9390 / FUN_004d8940 line texts: "Kompaßkurs: N Grad", "Entfernung: N m", "Preis: N Credits", "Tiefe: -"
    const bool linesOk = fe.debugText(31).rfind("Kompa", 0) == 0 && fe.debugText(31).find("Grad") != std::string::npos &&
                         fe.debugText(32).rfind("Entfernung: ", 0) == 0 &&
                         fe.debugText(35) == "Preis: " + std::to_string(expect) + " Credits" &&
                         fe.debugText(30) == "Tiefe: -";
    fe.text("3");                 // field 26: "103"? -> start "10", focus needed: set directly below
    fe.click(567 + 5, 282 + 5);   // Ok
    const bool conf = fe.teleportConfirmed && fe.player.credits == 1000 - expect;
    if (conf) world.teleportTo(fe.nav.navX, fe.nav.navZ, fe.nav.height);
    const Vec3 end = world.subPos();
    const bool moved = conf && std::abs(end.x - fe.nav.navX) < 1 &&
                       std::abs(end.y - (world.groundHeight(end.x, end.z) + fe.nav.height * 100.0f)) < 1;
    // with sea level (terrain +0x5C = 524288) and ground: height 999 m > maximum -> corrected to the maximum
    FrontEnd::NavInfo n2 = n;
    n2.sea = world.seaLevel();
    n2.playerY = world.subPos().y;
    n2.ground = [&](float x, float z) { return world.groundHeight(x, z); };
    fe.openNavigation(n2);
    fe.click(mx, my + 15);
    fe.click(505, 103);  // height field 26
    fe.key(8); fe.key(8);
    fe.text("999");
    fe.click(567 + 5, 282 + 5);
    const float gt = world.groundHeight(fe.nav.navX, fe.nav.navZ);
    const int maxH = int(((world.seaLevel() - gt) + 0x733c) / 100);
    // 1174 m of water here: 999 m is below the maximum and the depth rule (5000..390000) holds -> allowed
    const float d999 = world.seaLevel() + (300 - 999) * 100.0f - gt;
    const bool capped = fe.teleportConfirmed == (999 <= maxH && d999 >= 5000 && d999 <= 390000);
    // FUN_004db770: non-digit + Return -> OK box 613; Ok with h < 4 -> var_dlg 0x17 "... als 4"; dangerous depth ->
    // question 0x29, Ok jumps without paying
    fe.openNavigation(n2);
    fe.click(mx, my + 15);
    fe.click(505, 103);
    fe.key(8); fe.key(8);
    fe.text("1a");
    fe.key(13);
    const bool badInput = fe.okBox() == fe.catalog().text(613);
    fe.key(13);  // close the box
    fe.click(505, 103);
    fe.key(8); fe.key(8);
    fe.text("2");
    fe.key(13);
    fe.click(567 + 5, 282 + 5);  // Ok
    const bool lowMsg = fe.debugNavMsg() == 0x17 && fe.debugNavMsgText(0x34) == "als 4" &&
                        fe.debugNavMsgText(23).rfind("Die H", 0) == 0 && !fe.teleportConfirmed;
    fe.click(567 + 5, 282 + 5);  // var_dlg Ok closes
    const bool closed = fe.debugNavMsg() == 0 && fe.state() == FrontEnd::State::Navigation;
    const int hDeep = maxH - 10;  // water depth < 5000 at the target
    fe.click(505, 103);
    fe.key(8);
    fe.text(std::to_string(hDeep));
    fe.key(13);
    const int creditsBefore = fe.player.credits;
    fe.click(567 + 5, 282 + 5);
    const bool question = fe.debugNavMsg() == 0x29 && fe.debugNavMsgText(44).rfind("Willst", 0) == 0;
    fe.click(567 + 5, 282 + 5);  // Ok: jump without paying
    const bool freeJump = question && fe.teleportConfirmed && fe.player.credits == creditsBefore && fe.nav.height == hDeep;
    std::printf("teleport messages: bad input %d, low %d closed %d, depth question %d free %d\n", badInput, lowMsg,
                closed, question, freeJump);
    teleportOk = CK(pads.size() == 32) && CK(first == 0) && CK(second == -1) && CK(conf) && CK(moved) &&
                 CK(expect > 0) && CK(capped) && CK(linesOk) && CK(world.seaLevel() == 524288.0f) && CK(badInput) &&
                 CK(lowMsg) && CK(closed) && CK(freeJump);
    std::printf("teleport rules: sea %.0f, ground %.0f, max height %d m, rules ok %d\n", world.seaLevel(), gt, maxH,
                capped);
    std::printf("teleport: pads %zu, entered %d/%d, cost %d, credits %d, confirmed %d, moved %d, lines %d ('%s')\n",
                pads.size(), first, second, expect, fe.player.credits, fe.teleportConfirmed, moved, linesOk,
                fe.debugText(35).c_str());
  }
  // Cameras (FUN_004d60b0): C -> PHOTO.DLG with the name field; Return adds a camera 5 m above the SARAC; same name
  // refused; "Betrachte" views from it; savegame round trip; the photo list in the map screen sets the nav point
  if (section({"camera"})) {
    FrontEnd fe(*vfs);
    TestWorld world(*vfs);
    fe.player.ship.load(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    FrontEnd::NavInfo n;
    n.camera = true;
    n.newCamera = true;
    fe.openNavigation(n);
    const bool focus = fe.wantsTextInput();
    fe.text("Riff");
    fe.key(13);
    bool added = false;
    if (fe.cameraAddRequested) {
      fe.cameraAddRequested = false;
      added = world.addCamera(fe.cameraAddName);
      fe.setCameras(fe.player.cameras);
    }
    const bool dup = !world.addCamera("Riff");
    world.addCamera("Zweite");
    const Player::Camera c0 = fe.player.cameras.empty() ? Player::Camera{} : fe.player.cameras[0];
    const bool above = std::abs(c0.y - (world.subPos().y + 500)) < 1;
    world.viewCamera(0);
    bool viewing = world.view() == World::View::Photo;
    {  // controls (FUN_004b44b0 / FUN_004b4550): 50 right-arrow events 20 ms apart -> 49 steps of forward += side * 20
      // >> 10, renormalised (~0.957 rad); 10 up events -> 9 steps (~0.18 rad); 5 resets; stored camera unchanged
      auto yawOf = [&] { return std::atan2(double(world.photoFwd()[0]), double(world.photoFwd()[2])); };
      const double y0 = yawOf();
      for (int i = 0; i < 50; ++i) {
        world.photoKey(World::PhotoRight);
        world.update(0.02f);
      }
      double turned = yawOf() - y0;
      if (turned < -3.14159) turned += 6.28318;
      world.photoKeyOther();
      for (int i = 0; i < 10; ++i) {
        world.photoKey(World::PhotoUp);
        world.update(0.02f);
      }
      const double tilted = std::asin(world.photoFwd()[1] / 1024.0);
      // the other two directions (FUN_004b4410 / FUN_004b45f0) from the stored camera: about mirrored (the integer
      // steps and the renormalisation round differently, left 0.86 against right 0.89 rad)
      world.resetPhotoView();
      for (int i = 0; i < 50; ++i) {
        world.photoKey(World::PhotoLeft);
        world.update(0.02f);
      }
      double turnedLeft = yawOf() - y0;
      if (turnedLeft > 3.14159) turnedLeft -= 6.28318;
      world.resetPhotoView();
      for (int i = 0; i < 10; ++i) {
        world.photoKey(World::PhotoDown);
        world.update(0.02f);
      }
      const double tiltedDown = std::asin(world.photoFwd()[1] / 1024.0);
      const bool mirrored = turnedLeft < -0.83 && turnedLeft > -0.96 && tiltedDown < -0.13 && tiltedDown > -0.18;
      world.resetPhotoView();
      const bool reset =
          world.photoFwd()[0] == fe.player.cameras[0].f[0] && world.photoFwd()[2] == fe.player.cameras[0].f[2];
      const int* F = world.photoFwd();
      const int* U = world.photoUp();
      const int dotFU = F[0] * U[0] + F[1] * U[1] + F[2] * U[2];  // rows stay orthogonal (FUN_00553370 renormalises)
      // integer steps (>> 10, shiftDiv towards zero) give a bit less than 49 * atan(20 / 1024)
      viewing = viewing && turned > 0.85 && turned < 0.96 && tilted > 0.13 && tilted < 0.18 && reset && mirrored &&
                std::abs(dotFU) < 1024 * 8 &&
                std::abs(fe.player.cameras[0].yaw - c0.yaw) < 1e-6f;
      std::printf("camera view controls: turned %.3f rad by 50 events (left %.3f), tilted %.3f (down %.3f), reset %d\n", turned,
                  turnedLeft, tilted, tiltedDown, reset);
    }
    SaveGame sg;
    sg.name = "camtest";
    sg.player = fe.player;
    const auto file = tmpDir() / "opensarac_cam.sav";
    auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
    std::filesystem::remove(file);
    const bool saved = rd && rd->player.cameras.size() == 2 && rd->player.cameras[0].name == "Riff" &&
                       std::abs(rd->player.cameras[0].y - c0.y) < 1 && rd->player.cameras[0].u[1] == c0.u[1] &&
                       rd->player.cameras[0].f[2] == c0.f[2];
    // map screen: line 1 of the photo list (35) -> nav point = camera 2
    FrontEnd::NavInfo m;
    m.cameras = fe.player.cameras;
    m.ground = [&](float x, float z) { return world.groundHeight(x, z); };
    fe.openNavigation(m);
    fe.setCameras(fe.player.cameras);
    const bool listHidden = fe.debugHidden(35) && !fe.debugHidden(26);  // FUN_004daf70(0): input view first
    fe.click(456 + 5, 282 + 5);  // 8 "Kameraliste An/Aus" -> list view (FUN_004daf70(1))
    const bool listShown = !fe.debugHidden(35) && fe.debugHidden(26) && !fe.debugHidden(29);
    // click into list 35 (466, 215): first line height ~ font 11 -> second line at +14
    for (int y = 216; y < 250 && fe.selectedCamera != 1; ++y) fe.click(470, y);
    // FUN_004d97d0 event 0x26: height = (camera y - ground) / 100, shown in line 29; the hidden input keeps "20"
    const int wantH =
        int((fe.player.cameras[1].y - world.groundHeight(fe.player.cameras[1].x, fe.player.cameras[1].z)) / 100.0f);
    const bool nav = listHidden && listShown && fe.selectedCamera == 1 && fe.nav.navSet &&
                     fe.nav.navX == fe.player.cameras[1].x && fe.debugText(26) == "20" &&
                     fe.debugText(29) == fe.catalog().text(62) + " " + std::to_string(wantH) + " " + fe.catalog().text(60);
    // navigation map (FUN_004a12c0 / FUN_004a18f0): camera cross (255,255,0), selected camera on PHOTO over red;
    // AUTOPILO navigation point = filled square (80,255,180)
    bool navMap = false;
    {
      std::vector<uint16_t> nfb(640 * 480, 0);
      auto at = [&](float x, float z, int& mx, int& my) {
        mx = ((int(std::floor(x / 4096.0f)) + 512) & 1023) * 450 / 1024;
        my = ((512 - int(std::floor(z / 4096.0f)) - 1) & 1023) * 450 / 1024;
      };
      fe.player.cameras[1].x += 100000;  // away from the player cross (drawn last)
      const Player::Camera cm = fe.player.cameras[1];
      int cx, cy;
      at(cm.x, cm.z, cx, cy);
      world.drawNavMap(nfb.data(), 0, 15, 0, 1, false, 0, 0);
      const uint16_t yellow = 0xFFE0, red = 0xF800;
      const bool cross = nfb[size_t(15 + cy) * 640 + cx + 2] == yellow && nfb[size_t(15 + cy + 2) * 640 + cx + 1] == red;
      if (!cross) std::printf("nav map pixels at %d,%d: %04X %04X\n", cx, cy, nfb[size_t(15 + cy) * 640 + cx + 2], nfb[size_t(15 + cy + 2) * 640 + cx + 1]);
      std::fill(nfb.begin(), nfb.end(), 0);
      const float tx = cm.x + 200000, tz = cm.z;
      int nx, ny;
      at(tx, tz, nx, ny);
      world.drawNavMap(nfb.data(), 0, 15, 1, -1, true, tx, tz);
      const uint16_t navC = uint16_t(((0x50 & 0xf8) << 8) | ((0xff & 0xfc) << 3) | (0xb4 >> 3));
      fe.player.cameras[1].x -= 100000;
      navMap = cross && nfb[size_t(15 + ny + 2) * 640 + nx - 2] == navC;
      std::printf("navigation map: camera cross %d, nav square %d\n", cross, nfb[size_t(15 + ny + 2) * 640 + nx - 2] == navC);
    }
    world.deleteCamera(0);
    cameraOk = CK(navMap) && CK(focus) && CK(added) && CK(dup) && CK(above) && CK(viewing) && CK(saved) && CK(nav) &&
               CK(fe.player.cameras.size() == 1) && CK(world.view() == World::View::Cockpit);
    std::printf("cameras: focus %d, added %d, dup refused %d, above %d, view %d, saved %d, list->nav %d, left %zu\n", focus,
                added, dup, above, viewing, saved, nav, fe.player.cameras.size());
  }
  // Lights (FUN_004beb10 / FUN_0043b4c0): L cycles 1 -> 2 -> 3 -> 1; cockpit darkness 0 / 64 / 192; energy per
  // minute: base 0.1 + light 0.1 (mode 1) / 0.05 (mode 2) / 0 (mode 3)
  if (section({"light"})) {
    TestWorld world(*vfs);
    ShipSystems ship;
    ship.load(*vfs);
    world.setShip(&ship);
    // "Lichteffekte" (FUN_00457990 0x457c4d): with main lamps the cockpit darkness is 0x70 - 64 main - 32 side avg -
    // 16 marker (per 100) plus the LMASK0 mask; without the option 0xE0 - 128 - 64 - 32
    World::Graphics noLights;
    noLights.lights = false;
    const int d1 = world.viewDarkness();
    const bool mask1 = world.headlightMask();
    world.cycleLights();
    const int m2 = world.lightMode(), d2 = world.viewDarkness();
    world.setGraphics(noLights);
    const int d2off = world.viewDarkness();
    const bool maskOff = world.headlightMask();
    world.setGraphics({});
    world.cycleLights();
    const int m3 = world.lightMode(), d3 = world.viewDarkness();
    const bool mask3 = world.headlightMask();
    world.cycleLights();
    // screen mask in the rasterizer: +128 of 256 on a white triangle -> half a fog level range darker
    bool maskRast = false;
    {
      Rasterizer r(64, 64);
      std::vector<uint16_t> fb(64 * 64, 0);
      std::vector<uint8_t> tbl(32 * 32, 128);
      Camera c;
      r.begin(c, fb.data(), 0);
      r.setScreenMask(&tbl, 32, 32, 0, 0);
      RVertex a, b, d;
      a.p = {-500, -500, 100}; b.p = {500, -500, 100}; d.p = {0, 500, 100};
      r.triangle(a, b, d, nullptr, 0xFFFF);
      maskRast = (fb[32 * 64 + 32] >> 11) < 20 && (fb[32 * 64 + 32] >> 11) > 0;
    }
    const ShipClass cls = world.shipClassData();
    LifeSupport::Input in;
    in.lightMode = 1;
    const double e1 = LifeSupport::energyPerMinute(cls, in);
    in.lightMode = 3;
    const double e3 = LifeSupport::energyPerMinute(cls, in);
    // the renderer adds the darkness to every fog level (FUN_0044fa30): a white triangle right in front of the camera
    // stays (nearly) white at 0; at 192 (= fog level 12, FUN_0044f4e0 curves) red is gone (weight 0) and blue keeps
    // 19/64
    auto centre = [](float bias) {
      Rasterizer r(64, 64);
      std::vector<uint16_t> fb(64 * 64, 0);
      Camera c;
      c.fogBias = bias;
      r.begin(c, fb.data(), 0);
      RVertex a, b, d;
      a.p = {-500, -500, 100}; b.p = {500, -500, 100}; d.p = {0, 500, 100};
      r.triangle(a, b, d, nullptr, 0xFFFF);
      return int(fb[32 * 64 + 32]);
    };
    const int litC = centre(0), darkC = centre(192.0f / 256.0f);
    const int lit = litC >> 11, darkR = darkC >> 11, darkB = darkC & 31;
    // FUN_0044f960: 900 cm per level near the surface (depth 30000 -> p 5 -> 875), 400 at 600000, menu 10000 -> 895
    const bool fogOk = World::fogStep(30000) == 875 && World::fogStep(600000) == 400 && World::fogStep(10000) == 895;
    // look directions (FUN_00458b40 5..9, cameras FUN_00457990): forward axis of the camera = the ship's -side / side /
    // -forward / up / -up; eye = pos + forward 200 + up 100 (2/4/6) or up 100 (5/7/8/9); darkness per view
    bool looks = true;
    {
      auto camFwd = [&]() {
        const Camera& c = world.camera();
        return Vec3{std::sin(c.yaw) * std::cos(c.pitch), std::sin(c.pitch), std::cos(c.yaw) * std::cos(c.pitch)};
      };
      auto row = [](const int* r, float s) { return Vec3{r[0] * s / 1024, r[1] * s / 1024, r[2] * s / 1024}; };
      const Submarine& sb = world.sub();
      struct L { World::View v; const int* r; float s; int ahead; int dark; int mask; };
      // lights mode 1, full efficiency: main = side = marker = 100
      const L ls[] = {{World::View::Cockpit, sb.fwdRow(), 1, 200, 0, 0},
                      {World::View::Port, sb.sideRow(), -1, 0, 0x70 - 64 - 16 - 32, 1},
                      {World::View::Starboard, sb.sideRow(), 1, 0, 0x70 - 64 - 16 - 32, 1},
                      {World::View::Aft, sb.fwdRow(), -1, 200, 0xE0 - 32 - 16 - 32, -1},
                      {World::View::Up, sb.upRow(), 1, 0, 0xE0 - 32 - 8 - 48, -1},
                      {World::View::Down, sb.upRow(), -1, 0, 0xE0 - 32 - 32 - 48, -1}};
      for (const L& l : ls) {
        world.setView(l.v);
        const Vec3 f = camFwd(), e = row(l.r, l.s);
        const Vec3 eye = sb.pos + row(sb.fwdRow(), float(l.ahead)) + row(sb.upRow(), 100);
        const Vec3 d = world.camera().pos - eye;
        const bool ok = std::fabs(f.x - e.x) < 0.02f && std::fabs(f.y - e.y) < 0.02f && std::fabs(f.z - e.z) < 0.02f &&
                        std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) < 1.0f && world.viewDarkness() == l.dark &&
                        world.headlightMaskImage() == l.mask;
        if (!ok)
          std::printf("look %d: fwd %.2f %.2f %.2f vs %.2f %.2f %.2f, eye off %.1f, dark %d vs %d, mask %d\n", int(l.v),
                      f.x, f.y, f.z, e.x, e.y, e.z, std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z),
                      world.viewDarkness(), l.dark, world.headlightMaskImage());
        looks = looks && ok;
      }
      world.setView(World::View::Cockpit);
    }
    // resolution 2 / 3 (FUN_00530370 / FUN_00530470): rows doubled / 2x2 blocks; the kept low-res pixel samples the
    // full position 2 Y + 1 (half-pixel shifted render): row 0 of res 2 differs from row 0 of res 1 somewhere
    bool lowRes = false;
    {
      world.setView(World::View::Forward);
      std::vector<uint16_t> f1(640 * 480), f2(640 * 480), f3(640 * 480);
      World::Graphics g;
      g.visualEffects = false;  // no particles (FUN_005365c0 draws after the enlargement)
      world.setGraphics(g);
      world.draw(f1.data());
      g.resolution = 2;
      world.setGraphics(g);
      world.draw(f2.data());
      g.resolution = 3;
      world.setGraphics(g);
      world.draw(f3.data());
      world.setGraphics({});
      world.setView(World::View::Cockpit);
      bool rows = true, blocks = true;
      int diff = 0;
      for (int y = 0; y + 1 < 370; y += 2)  // above the mini sonar (drawn afterwards)
        for (int x = 0; x + 1 < 640; x += 2) {
          const size_t i = size_t(y) * 640 + size_t(x);
          rows = rows && f2[i] == f2[i + 640] && f2[i + 1] == f2[i + 641];
          blocks = blocks && f3[i] == f3[i + 1] && f3[i] == f3[i + 640] && f3[i] == f3[i + 641];
          diff += f2[i] != f1[i];
        }
      // smaller window (size 3): the border keeps whatever the frame buffer held (no colour fill in the original)
      std::vector<uint16_t> fs(640 * 480, 0x1234);
      World::Graphics gs;
      gs.screenSize = 3;
      world.setGraphics(gs);
      world.setView(World::View::Forward);
      world.draw(fs.data());
      world.setView(World::View::Cockpit);
      world.setGraphics({});
      const bool border = fs[0] == 0x1234 && fs[640 * 480 - 1] == 0x1234 && fs[240 * 640 + 320] != 0x1234;
      lowRes = CK(rows) && CK(blocks) && CK(diff > 0) && CK(border);
      std::printf("low resolution: rows %d, blocks %d, %d samples moved\n", rows, blocks, diff);
    }
    // order of new lights = first pass of the terrain walk FUN_00544ca0 -> FUN_00544f80 (A140): the cells of the view
    // square (half side R around the camera, turned to the heading) row by row, rows split only where the camera
    // column lies strictly inside; expected sequences checked against an independent Python rebuild of the asm
    bool cellOrder = false;
    {
      using C = std::vector<std::array<int, 2>>;
      // looking +z, camera in the middle of cell (0, 0), R one cell: z rows from the far side, x > 0 descending, then
      // [min..0] ascending
      const C a = World::terrainScan(2048, 2048, 0, 0, 1024, 4096, 12);
      const C ea{{1, 1}, {-1, 1}, {0, 1}, {1, 0}, {-1, 0}, {0, 0}, {1, -1}, {-1, -1}, {0, -1}};
      // looking -x (x rows ascending), slightly -z: the tip rows x = -1, 5 lie wholly beside the camera column z' = 0
      // and are walked in one direction
      const C b = World::terrainScan(10000, -3000, -1000, 0, -300, 9000, 12);
      const C eb{{-1, -1}, {-1, 0}, {0, -4}, {0, -3}, {0, -2}, {0, 1}, {0, 0}, {0, -1}, {1, -4}, {1, -3}, {1, -2},
                 {1, 1},   {1, 0},  {1, -1}, {2, -4}, {2, -3}, {2, -2}, {2, 1}, {2, 0}, {2, -1}, {3, -3}, {3, -2},
                 {3, 2},   {3, 1},  {3, 0},  {3, -1}, {4, -3}, {4, -2}, {4, 1}, {4, 0}, {4, -1}, {5, -3}, {5, -2}};
      // forward (700, -740): z rows ascending (fz < 0), x < camera column ascending, then descending to it
      const C c = World::terrainScan(-5000, 7000, 700, 0, -740, 9000, 12);
      const C ec{{-1, -2}, {-2, -2}, {0, -1}, {-1, -1}, {-3, -1}, {-2, -1}, {1, 0},  {0, 0},  {-1, 0},
                 {-4, 0},  {-3, 0},  {-2, 0}, {1, 1},   {0, 1},   {-1, 1},  {-5, 1}, {-4, 1}, {-3, 1},
                 {-2, 1},  {1, 2},   {0, 2},  {-1, 2},  {-5, 2},  {-4, 2},  {-3, 2}, {-2, 2}, {0, 3},
                 {-1, 3},  {-4, 3},  {-3, 3}, {-2, 3},  {-1, 4},  {-2, 4}};
      // steep view (|fy| > 900): the square stays axis-aligned (a = 0, b = R)
      const C d = World::terrainScan(100, 100, 0, 1000, 50, 6000, 12);
      const C ed{{1, 1},  {-2, 1},  {-1, 1},  {0, 1},  {1, 0},   {-2, 0},  {-1, 0},  {0, 0},
                 {1, -1}, {-2, -1}, {-1, -1}, {0, -1}, {1, -2},  {-2, -2}, {-1, -2}, {0, -2}};
      // FUN_00548290: bounding box of the camera and the far corners; past the map edge -> twice the map
      const auto r1 = World::scanCullRect({{{0, 600000, 0}, {100, 600000, 50}, {-300, 600000, 900}, {40, -5, 70},
                                            {10, 600000, -20}}}, {0, 600000, 0}, 4194304, 4194304);
      const auto r2 = World::scanCullRect({{{2097000, 0, 0}, {2097200, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}},
                                          {0, 0, 0}, 4194304, 4194304);
      cellOrder = CK(a == ea) && CK(b == eb) && CK(c == ec) && CK(d == ed) &&
                  CK((r1 == std::array<int, 4>{-300, -20, 100, 900})) &&
                  CK((r2 == std::array<int, 4>{-4194304, -4194304, 4194304, 4194304}));
      if (!cellOrder) {
        for (const C* s : {&a, &b, &c, &d}) {
          for (const auto& q : *s) std::printf("(%d,%d) ", q[0], q[1]);
          std::printf("\n");
        }
        std::printf("rect %d %d %d %d\n", r1[0], r1[1], r1[2], r1[3]);
      }
    }
    // more than 5 lights: the first five prepared in the walk get the entries; an explosion whose area (+- size)
    // reaches a cell visited earlier is prepared there; in one cell the newer explosion comes first
    bool lightOrder = false;
    {
      TestWorld w2(*vfs);
      w2.setPose(300.5f, 300.5f, 1500, 0, 0);
      World::Graphics gl;
      gl.lights = true;
      gl.visualEffects = false;
      w2.setGraphics(gl);
      std::vector<uint16_t> fb(640 * 480);
      w2.draw(fb.data());
      const Vec3 cp = w2.camera().pos;
      const int cs = 4096, kx = int(std::floor(cp.x / cs)), kz = int(std::floor(cp.z / cs));
      auto in = [&](int cx, int cz, float dx, float dz) { return Vec3{float(cx * cs) + dx, cp.y, float(cz * cs) + dz}; };
      const Vec3 e1 = in(kx, kz + 2, 2048, 2048), e2 = in(kx + 1, kz + 2, 300, 2048), e3 = in(kx - 1, kz + 2, 3796, 2048),
                 e4 = in(kx + 1, kz + 1, 300, 2048), e5 = in(kx, kz + 1, 2048, 2048), e6 = in(kx - 1, kz + 1, 3796, 2048),
                 e7 = in(kx, kz + 2, 1500, 1500);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e1, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e2, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e3, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e4, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      // area reaches cell (kx + 1, kz + 2)
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e5, {.frameMs = 1000, .sizeCm = 2100, .fixedFile = true});
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e6, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e7, {.frameMs = 1000, .sizeCm = 100, .fixedFile = true});
      w2.draw(fb.data());
      const std::vector<Vec3> got = w2.debugLightHolders(), want{e5, e2, e3, e7, e1};
      bool same = got.size() == want.size();
      for (size_t i = 0; same && i < got.size(); ++i) same = got[i].x == want[i].x && got[i].z == want[i].z;
      lightOrder = CK(same) && CK(w2.pointLightCount() == 5);
      if (!same) {
        std::printf("light holders (camera %.0f %.0f %.0f, cell %d %d, R %.0f):", cp.x, cp.y, cp.z, kx, kz, w2.camera().farZ);
        for (const Vec3& v : got) std::printf(" (%.0f %.0f)", v.x - float(kx * cs), v.z - float(kz * cs));
        std::printf("\n");
      }
    }
    lightOk = CK(cellOrder) && CK(lightOrder) && CK(lowRes) && CK(looks) && CK(d1 == 0) && CK(mask1) && CK(m2 == 2) &&
              CK(d2 == 0x70 - 64 - 16) && CK(d2off == 64) && CK(!maskOff) && CK(m3 == 3) && CK(d3 == 192) &&
              CK(!mask3) && CK(maskRast) && CK(world.lightMode() == 1) && CK(e1 > e3) && CK(lit >= 29) &&
              CK(darkR == 0) && CK(darkB >= 8) && CK(darkB <= 10) && CK(fogOk);
    std::printf("lights: darkness %d/%d/%d, modes %d/%d, energy/min %.3f vs %.3f, red %d -> %d, blue %d\n", d1, d2, d3, m2,
                m3, e1, e3, lit, darkR, darkB);
  }
  // Escape capsule (FUN_004be760 / FUN_004bb400 / FUN_004ca3f0): destruction -> message 201 .. 175 176 <home>; after the
  // return the home city's shipyard opens and cannot be left; the same SARAC type can be bought; then alive again
  if (section({"capsule"})) {
    FrontEnd fe(*vfs);
    fe.homeCity = 2;  // Gabriel
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setHomeCity("Gabriel", 2);
    // start mission on the Passage news (text 259 with item 40), Gabriel's news (memory 3) empty without wars
    const auto passNews = world.cityNewsFor(1).lines;
    const CatalogItem* mi = fe.catalog().find(40);
    const bool startMission = mi && passNews.size() == 1 && passNews[0].find("25000") != std::string::npos &&
                              passNews[0].find(mi->name) != std::string::npos && world.radio().slotChannel(3) == 991 &&
                              world.radio().messagesOf(991).empty();
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    for (int i = 0; i < 200 && !world.destroyed(); ++i) fe.player.ship.takeDamage(1000, 0);
    std::string msg;
    int capsuleTicks = 0;
    for (int t = 0; t < 1200 && !world.capsuleReady(); ++t, ++capsuleTicks) {
      world.update(0.02f);
      if (const std::string m = world.popMessage(); m.find(fe.catalog().text(201)) != std::string::npos) msg = m;
    }
    const bool ready = world.capsuleReady() && capsuleTicks >= 990 && capsuleTicks <= 1001;  // 20000 ms (FUN_004bb610)
    fe.enterCapsuleHome();
    const bool inYard = fe.state() == FrontEnd::State::Department && fe.currentCity == 0 && fe.player.capsule;
    fe.leaveDepartment();
    const bool stays = fe.state() == FrontEnd::State::Department;
    fe.player.credits = 10000000;
    const int cls = fe.player.shipClass;
    fe.click(0, 0);  // nothing
    const bool bought = [&] {  // buy the same type (button 224) with the current selection
      for (int y = 0; y < 480; y += 4)
        for (int x = 0; x < 640; x += 4)
          if (fe.debugHitAt(x, y) == 224) { fe.click(x, y); return true; }
      return false;
    }();
    const bool newShip = bought && !fe.player.capsule && fe.player.shipClass == cls && !fe.player.ship.destroyed();
    if (newShip) world.recoverFromCapsule();
    // Alt+P (FUN_00460280): an intact SARAC is destroyed on purpose -> capsule; a second press does nothing
    const bool released = world.releaseCapsule() && world.destroyed();
    world.update(0.02f);
    const bool releasedCapsule = world.inCapsule() && !world.releaseCapsule();
    world.recoverFromCapsule();
    // A225: demo revival FUN_00532b90 - homeless: ban bit of +0x3CE cleared, credits -10000, joined again,
    // start equipment; the SARAC comes back alive in front of a gate of the first world city (FUN_004c0ad0)
    bool demoRevive = false;
    {
      world.releaseCapsule();
      world.update(0.02f);
      const bool caps = world.inCapsule();
      fe.mode = GameMode::Demo;
      fe.homeCity = 0;
      fe.player.lastHome = 3;
      fe.player.banned = 0x4 | 0x1;
      fe.player.credits = 50000;
      fe.cityJoins.clear();
      fe.reviveDemo();
      world.reviveDemo();
      float best = 1e9f;
      for (const auto& [inst, g] : world.cityGates(0)) {
        const Vec3 d = world.gateExitPoint(inst, g) - world.subPos();
        best = std::min(best, std::sqrt(d.x * d.x + d.z * d.z));
      }
      demoRevive = CK(caps) && CK(!world.inCapsule()) && CK(!world.destroyed()) && CK(fe.homeCity == 3) &&
                   CK(fe.player.banned == 0x1) && CK(fe.player.credits == 40000) && CK(fe.cityJoins.size() == 1) &&
                   CK(!world.cityGates(0).empty()) && CK(best < 3000.0f) && CK(cargo::itemCount(fe.player) > 0);
      std::printf("demo revival: home %d, credits %ld, gate distance %.0f\n", fe.homeCity, long(fe.player.credits), best);
      fe.mode = GameMode::Full;
    }
    capsuleOk = CK(demoRevive) && CK(startMission) && CK(msg.find("Gabriel") != std::string::npos) && CK(ready) &&
                CK(inYard) && CK(stays) && CK(newShip) && CK(released) && CK(releasedCapsule) &&
                CK(!world.destroyed()) && CK(!world.inCapsule());
    std::printf("capsule release key: destroyed %d, capsule %d\n", released, releasedCapsule);
    std::printf("capsule: '%s', ready %d, yard %d, stays %d, bought same type %d, alive %d\n", msg.c_str(), ready,
                inYard, stays, newShip, !world.destroyed());
  }
  // Dormant mode (GO_DORM.DLG / FUN_004d6e30 / FUN_004b66a0): question or depth warning, Ok -> 10 s countdown (text
  // 232), the session ends at sea (save "dormant"), the next start continues there
  if (section({"dormant"})) {
    const auto dir = tmpDir() / "opensarac_dormant_test";
    std::filesystem::create_directories(dir);
    FrontEnd fe(*vfs);
    fe.saveDir = dir;
    fe.playerName = "Schlaefer";
    fe.homeCity = 2;
    fe.newPlayer();
    fe.installStartTanks();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 45, 0);
    world.update(0.02f);
    FrontEnd::NavInfo n;
    n.dormant = true;
    n.tooDeep = world.tooDeepForDormant();
    fe.openNavigation(n);
    fe.click(567 + 5, 282 + 5);  // Ok (6)
    const bool conf = fe.dormantConfirmed;
    if (conf) world.startDormant();
    // FUN_004b66a0: state 1 sinks (half range) until ground contact, then the 10 s countdown (state 2)
    std::string msg;
    float t = 0, tGround = -1;
    const float y0 = world.subPos().y;
    float yGround = y0;
    bool countdownSilent = true;
    for (; t < 60 && !world.dormantDone(); t += 0.02f) {
      world.update(0.02f);
      if (tGround < 0 && world.dormantCounting()) {
        tGround = t;
        yGround = world.subPos().y;
      }
      if (const std::string m = world.popMessage(); !m.empty()) {
        if (msg.empty()) msg = m;
        countdownSilent = countdownSilent && world.messageSilent();  // FUN_0043a880(..., 1, 1): no WARNING
      }
    }
    const bool sank = tGround >= 0 && yGround < y0 - 100 &&
                      std::abs(yGround - world.groundHeight(world.subPos().x, world.subPos().z)) < 2000;
    std::printf("dormant sink: %.1f s, y %.0f -> %.0f (ground %.0f)\n", tGround, y0, yGround,
                world.groundHeight(world.subPos().x, world.subPos().z));
    const Vec3 p = world.subPos();
    fe.endSessionDormant(p.x, p.y, p.z, world.subYaw(), world.tooDeepForDormant());
    auto rd = readSave(dir / saveFileName("Schlaefer"));
    const bool saved = rd && rd->player.dormant && std::abs(rd->player.seaX - p.x) < 1;
    FrontEnd fe2(*vfs);  // next start: main menu "Spiel" (4) -> straight into the world
    fe2.saveDir = dir;
    fe2.playerName = "Schlaefer";
    fe2.jumpTo(FrontEnd::State::MainMenu);
    for (int y = 0; y < 480 && fe2.state() == FrontEnd::State::MainMenu; y += 4)
      for (int x = 0; x < 640; x += 4)
        if (fe2.debugHitAt(x, y) == 4) { fe2.click(x, y); break; }
    const bool resumed = fe2.state() == FrontEnd::State::World && fe2.resumeAtSea && fe2.player.dormant &&
                         fe2.seaLoading();  // FUN_00476000 -> FUN_00472180 (text 38)
    std::filesystem::remove_all(dir);
    dormantOk = CK(countdownSilent) && CK(conf) && CK(msg.find(fe.catalog().text(232)) != std::string::npos) && CK(sank) && CK(t - tGround >= 9.9f) &&
                CK(t - tGround < 10.2f) && CK(saved) &&
                CK(resumed) && CK(fe.state() == FrontEnd::State::MainMenu);
    std::printf("dormant: confirmed %d, '%s', done after %.1f s, saved %d, resumed at sea %d (too deep %d)\n", conf,
                msg.c_str(), t, saved, resumed, n.tooDeep);
  }
  // Schleichfahrt (Q, FUN_004be4e0(1)): stop, lights 4, text 126; steering refused (FUN_004bdca0 118 + 125); Q again ->
  // text 127, off after 5000 ms (lights 1); E during it -> engines on at the end; E in the dormant mode ends it
  // HUD message window (FUN_0043a880): each text carries its duration (3000 ms default) and the silent flag to the
  // next popMessage; a text set without a duration keeps the one still pending; popping resets both
  if (section({"messageWindow"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const Catalog cat = loadCatalog(*vfs);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    while (!world.popMessage().empty()) {}
    world.toggleAutopilot();  // no navigation point: text 277 without a duration
    const std::string noNav = world.popMessage();
    const int noNavMs = world.messageMs();
    const bool noNavLoud = !world.messageSilent();
    const Vec3 p = world.subPos();
    world.teleportTo(p.x + 100000, p.z, 15);  // text 214, 5000 ms
    const std::string tele = world.popMessage();
    const int teleMs = world.messageMs();
    world.teleportTo(p.x, p.z, 15);
    world.toggleAutopilot();  // replaces the text, the pending 5000 ms stay
    const std::string over = world.popMessage();
    const int overMs = world.messageMs();
    const std::string none = world.popMessage();  // nothing pending: empty, the duration is back to 3000
    const int noneMs = world.messageMs();
    world.showNetMessage("net");
    const std::string net = world.popMessage();
    const int netMs = world.messageMs();
    messageWindowOk = CK(noNav == cat.text(277)) && CK(noNavMs == 3000) && CK(noNavLoud) && CK(tele == cat.text(214)) &&
                      CK(teleMs == 5000) && CK(over == cat.text(277)) && CK(overMs == 5000) && CK(none.empty()) &&
                      CK(noneMs == 3000) && CK(net == "net") && CK(netMs == 3000);
    std::printf("messageWindow: '%s' %d, '%s' %d, '%s' %d, '%s' %d\n", noNav.c_str(), noNavMs, tele.c_str(), teleMs,
                over.c_str(), overMs, net.c_str(), netMs);
  }
  // the world context refers to the world's own clock, catalog, messages, SARAC, ship, player, terrain and objects;
  // members set later (ship, player, mixer) are seen through it
  if (section({"worldContext"})) {
    TestWorld world(*vfs);
    const WorldContext& c = world.context();
    const bool before = c.ship == nullptr && c.player == nullptr && c.mixer == nullptr;
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const Catalog cat = loadCatalog(*vfs);
    const double t0 = c.clockMs;
    world.debugAdvanceClock(250);
    world.showNetMessage("ctx");
    const bool msg = c.messages.text == "ctx" && world.popMessage() == "ctx" && c.messages.text.empty();
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    worldContextOk = CK(before) && CK(c.ship == &pl.ship) && CK(c.player == &pl) && CK(c.clockMs == t0 + 250) &&
                     CK(msg) && CK(&c.sub == &world.sub()) && CK(c.sub.pos.x == world.subPos().x) &&
                     CK(c.terrain != nullptr) && CK(c.terrain->width == world.terrainWidth()) &&
                     CK(!c.objects.empty()) && CK(c.catalog.text(277) == cat.text(277));
  }
  if (section({"silent"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.subAction(SubAction::ThrottleUp, true);
    for (int i = 0; i < 50; ++i) world.update(0.02f);
    world.subAction(SubAction::ThrottleUp, false);
    const bool driving = world.sub().engines && world.sub().throttlePercent() > 0;
    world.popMessage();
    world.silentKey();
    const bool on = world.silentRunning() && !world.messageSilent() && !world.sub().engines &&
                    world.sub().throttlePercent() == 0 && world.lightMode() == 4 &&
                    world.popMessage() == fe.catalog().text(126);
    world.subAction(SubAction::ThrottleUp, true);
    for (int i = 0; i < 10; ++i) world.update(0.02f);
    world.subAction(SubAction::ThrottleUp, false);
    const bool refused = world.sub().throttlePercent() == 0 &&
                         world.popMessage() == fe.catalog().text(118) + "\n" + fe.catalog().text(125);
    world.engineKey();  // ends silent running, engines on afterwards
    const bool ending = world.silentEndMs() == 5000 && world.popMessage() == fe.catalog().text(127);
    for (int i = 0; i < 240; ++i) world.update(0.02f);
    const bool still = world.silentRunning() && !world.sub().engines;
    for (int i = 0; i < 15; ++i) world.update(0.02f);
    const bool off = !world.silentRunning() && world.lightMode() == 1 && world.sub().engines;
    world.startDormant();
    world.update(0.02f);
    world.engineKey();
    const bool wake = !world.dormantRunning() && world.silentRunning() && world.silentEndMs() == 5000;
    // Strg Alt F3 (FUN_004608d0, DAT_005dc5c8): without quartering the height of a non-planar cell changes somewhere
    bool quarterDiff = false;
    for (float dx = 0; dx < 20000 && !quarterDiff; dx += 137) {
      const float x = 30000 + dx, z = 30000 + dx * 0.7f;
      const float h1 = world.groundHeight(x, z);
      Terrain::quartering = false;
      const float h0 = world.groundHeight(x, z);
      Terrain::quartering = true;
      quarterDiff = std::abs(h1 - h0) > 1;
    }
    // Strg Alt F2 (FUN_00460920): the movers' light cones off and on again
    world.toggleMoverCones();
    const bool cones = !world.moverCones();
    world.toggleMoverCones();
    silentOk = CK(driving) && CK(on) && CK(refused) && CK(ending) && CK(still) && CK(off) && CK(wake) &&
               CK(quarterDiff) && CK(cones) && CK(world.moverCones());
    std::printf("silent: on %d refused %d ending %d still %d off %d dormant->silent %d\n", on, refused, ending, still, off, wake);
  }
  // Energy failure (FUN_004b66a0 0x4b7205..): message 200 once, engines off, sinking with half range until the lowest
  // test point is within 300 of the ground (vtable +0x3C >= -300)
  if (section({"noEnergy"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    for (int sl = 0; sl < int(fe.player.ship.slots().size()); ++sl) fe.player.ship.removeTank(sl);
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    const float g = world.groundHeight(world.subPos().x, world.subPos().z);
    world.debugEmptyEnergyReserve();
    std::string msg;
    const float y0 = world.subPos().y;
    float y1 = y0;  // after 10 s: later a passing animal may push the resting SARAC (FUN_004b66a0 object push)
    for (int i = 0; i < 1000; ++i) {
      world.update(0.02f);
      if (const std::string m = world.popMessage(); !m.empty() && msg.empty()) msg = m;
      if (i == 499) y1 = world.subPos().y;
    }
    const int gap =
        world.sub().groundGap(CollisionEnv{[&](float x, float z) { return world.groundHeight(x, z); }, {}, {}});
    noEnergyOk = CK(msg == fe.catalog().text(200)) && CK(y1 < y0 - 100) && CK(gap >= -301) && CK(!world.sub().engines);
    std::printf("no energy gap %d\n", gap);
    std::printf("no energy: '%s', y %.0f -> %.0f (ground %.0f), engines %d\n", msg.c_str(), y0, y1, g,
                int(world.sub().engines));
  }
  // Options (FUN_004d0b10 / FUN_004ccd80): main menu 3 -> OPTIONS.DLG, 2 -> MUS_SOU.DLG; bar button 25 = sound level 8,
  // check box 34 switches the music off; Ok stores sarac.cfh (0x9B bytes like FUN_004274b0), Abbrechen restores
  // Floating particles (FUN_00532e50 / FUN_005365c0 / FUN_00536050): 2222 groups around the camera, drawn after the
  // scene in RGB(50,150,250) shades (only with "Visuelle Effekte"); a view change scatters them anew
  // fingerprint of particles, ground bubbles and debris (--verbose): 600 frames near the ground with a slow turn, a
  // view change and a teleport (both scatter the particles), a police boat wreck in front; whole picture, bubble
  // kinds and places, drawn particles and debris count per frame; compared before and after moving code
  if (section({"ambientTrack"})) {
    TestWorld world(*vfs);
    world.setView(World::View::Forward);
    world.setPose(300, 300, 400, 40, 0);
    std::vector<uint16_t> fb(640 * 480);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    int drawnMax = 0, bubblesMax = 0, debrisMax = 0;
    for (int t = 0; t < 600; ++t) {
      if (t == 50) world.debugDebris("object\\maat\\police\\maat.ob", 3000);
      if (t == 200) world.setView(World::View::Forward);
      if (t == 400) world.teleportTo(world.subPos().x + 20000, world.subPos().z, 40);
      world.update(0.02f);
      world.draw(fb.data());
      for (uint16_t c : fb) mix(c);
      mix(world.particlesDrawn());
      mix(world.debrisCount());
      for (size_t i = 0; i < world.bubbleCount(); ++i) {
        mix(world.bubbleKind(i));
        mix(int64_t(world.bubblePos(i).x * 16));
        mix(int64_t(world.bubblePos(i).z * 16));
      }
      drawnMax = std::max(drawnMax, world.particlesDrawn());
      bubblesMax = std::max(bubblesMax, int(world.bubbleCount()));
      debrisMax = std::max(debrisMax, world.debrisCount());
    }
    for (const auto& bs : world.bubbleStarts()) mix(int64_t(bs.start * 16));
    std::printf("ambientTrack: particles %d, bubbles %d, debris %d, starts %zu, %016llx\n", drawnMax, bubblesMax,
                debrisMax, world.bubbleStarts().size(), (unsigned long long)h);
    ambientTrackOk = CK(drawnMax > 5) && CK(bubblesMax >= 1) && CK(debrisMax > 1);
  }
  if (section({"particles"})) {
    TestWorld world(*vfs);
    world.setView(World::View::Forward);
    std::vector<uint16_t> fb(640 * 480);
    world.draw(fb.data());
    world.draw(fb.data());
    const size_t n = world.particleCount();
    const int drawn = world.particlesDrawn();
    // a camera jump alone does not scatter them (DAT_00643c84 only from the view, teleport, return to the sea): far
    // away they wrap back by 2 * 0x1000 per frame and axis (FUN_00536050) - nothing drawn; the teleport scatters them
    const Vec3 home = world.subPos();
    world.teleportSub(home + Vec3{300000, 0, 0});
    world.draw(fb.data());
    const int drawnJump = world.particlesDrawn();
    world.teleportTo(home.x + 300000, home.z, 40);
    world.draw(fb.data());
    world.draw(fb.data());
    const int drawnTele = world.particlesDrawn();
    world.teleportSub(home);
    world.setView(World::View::Forward);
    world.draw(fb.data());
    world.draw(fb.data());
    std::printf("particles after a jump %d, after the teleport %d\n", drawnJump, drawnTele);
    // blue dominates green in the particle colour (b 31 of 31, g 37 of 63 unfogged) - count such pixels
    int bluish = 0;
    for (uint16_t c : fb) bluish += (c & 31) > 20 && ((c >> 11) & 31) < (c & 31) / 2;
    // ground bubbles (FUN_00535b20): up to 4, start (0) -> loop (1) once the 8 x 120 ms flick ran -> end (2)
    size_t maxBubbles = 0;
    bool kind1 = false, kind2 = false, grounded = true;
    world.setPose(300, 300, 400, 40, 0);  // 4 m above the ground (bubbles farther than 5000 cm in 3D are removed)
    for (int t = 0; t < 1500; ++t) {  // 30 s, turning slowly so that bubbles come into view
      world.update(0.02f);
      world.draw(fb.data());
      maxBubbles = std::max(maxBubbles, world.bubbleCount());
      for (size_t i = 0; i < world.bubbleCount(); ++i) {
        if (world.bubbleKind(i) == 0) {  // vtable +0x28 = FUN_004b04e0: lowest point on the ground (not ground + 200)
          const Vec3 bp = world.bubblePos(i);
          grounded = grounded && std::fabs(bp.y + world.bubbleMinY(i) - world.groundHeight(bp.x, bp.z)) < 1.0f;
        }
        kind1 = kind1 || world.bubbleKind(i) == 1;
        kind2 = kind2 || world.bubbleKind(i) == 2;
      }
    }
    World::Graphics off;
    off.visualEffects = false;
    world.setGraphics(off);
    world.draw(fb.data());
    const int drawnOff = world.particlesDrawn();
    const size_t nOff = world.particleCount();
    // A166: a successor starts with its predecessor's drawn distance (+0x24 is uninitialised in the original); with
    // the camera of the last draw that is its own distance within one frame of movement (the first ones still carry
    // the distance drawn before the jump of setPose, like +0x24 of any drawn object after a teleport)
    int inherited = 0, near = 0;
    for (const auto& bs : world.bubbleStarts()) {
      inherited += bs.start == bs.pred;
      near += std::fabs(bs.start - bs.actual) < 50.0f;
    }
    const int starts = int(world.bubbleStarts().size());
    std::printf("bubbles: max %zu, loop %d, end %d, off %zu, inherited %d/%d, near %d\n", maxBubbles, kind1, kind2,
                world.bubbleCount(), inherited, starts, near);
    const bool bubblesOk = CK(starts > 0) && CK(inherited == starts) && CK(near >= starts - 2) && CK(grounded) &&
                           CK(maxBubbles >= 1) && CK(maxBubbles <= 4) && CK(kind1) && CK(kind2) &&
                           CK(world.bubbleCount() == 0);
    std::printf("particles: %zu groups, %d drawn, %d bluish pixels, off: %d / %zu\n", n, drawn, bluish, drawnOff, nOff);
    particlesOk = CK(drawnJump == 0) && CK(drawnTele > 5) && CK(bubblesOk) && CK(n == 2222) && CK(drawn > 5) && CK(bluish > 5) && CK(drawnOff == 0) && CK(nOff == 0);
  }
  if (section({"joystick"})) {
    // FUN_0048dab0 / FUN_004624a9 / FUN_00462689 / FUN_00462749 with the winmm default range 0..65535
    joy::Calib c;
    const joy::Derived d = joy::derive(c);
    const bool derived = CK(d.dead == 4095) && CK(d.sxNeg == 19114) && CK(d.sxPos == 19115) && CK(d.rDead == 4095) &&
                         CK(d.srNeg == 28672) && CK(d.z1 == 3276) && CK(d.z13 == 42597) && CK(d.z19 == 62258);
    const int full = joy::stickAxis(0, c.xC, d.dead, d.sxNeg, d.sxPos);
    const bool axes = CK(full == -768) && CK(joy::stickRate(-full) == 20) &&
                      CK(joy::stickAxis(c.xC + 4000, c.xC, d.dead, d.sxNeg, d.sxPos) == 0) &&
                      CK(joy::stickAxis(c.xC + 4095 + 1911, c.xC, d.dead, d.sxNeg, d.sxPos) == 51) &&
                      CK(joy::stickRate(51) == 1) && CK(joy::rudderAxis(65535, c, d) == 512) &&
                      CK(joy::rudderRate(512) == 20);
    joy::Calib inv = c;  // inverted rudder (Rmax < Rmin): the sign turns
    std::swap(inv.rMin, inv.rMax);
    const bool invRudder = CK(joy::rudderAxis(65535, inv, joy::derive(inv)) == -512);
    int last = joy::kThrottleUnset, t = -99;
    const bool first = !joy::throttleTarget(30000, c, d, last, t) && last == 30000;
    const bool t100 = joy::throttleTarget(0, c, d, last, t) && t == 100;
    const bool small = !joy::throttleTarget(1000, c, d, last, t) && last == 0;  // < 65535 / 25
    const bool t50 = joy::throttleTarget(22937, c, d, last, t) && t == 50;
    const bool t0 = joy::throttleTarget(50000, c, d, last, t) && t == 0;
    const bool tRev = joy::throttleTarget(65535, c, d, last, t) && t == -10;
    joy::Calib zi = c;
    std::swap(zi.zMin, zi.zMax);
    int lastI = 0, ti = 0;
    const bool tInv = joy::throttleTarget(65535, zi, joy::derive(zi), lastI, ti) && ti == 100;
    const bool throttle = CK(first) && CK(t100) && CK(small) && CK(t50) && CK(t0) && CK(tRev) && CK(tInv);
    const bool pov = CK(joy::povView(0) == 8) && CK(joy::povView(90) == 7) && CK(joy::povView(180) == 6) &&
                     CK(joy::povView(270) == 5) && CK(joy::povView(-1) == -1) && CK(joy::povView(45) == 0);
    // periph.cfh: 11 int32 = 0x2C bytes; another size keeps the values
    const auto dir = tmpDir() / "opensarac_joy_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    joy::Calib sc;
    sc.xMin = 7;
    sc.zMax = 1234;
    joy::Calib rd;
    const bool file = CK(joy::saveCalib(dir / "periph.cfh", sc)) && CK(std::filesystem::file_size(dir / "periph.cfh") == 0x2C) &&
                      CK(joy::loadCalib(dir / "periph.cfh", rd)) && CK(rd.xMin == 7 && rd.zMax == 1234);
    // the player: stick left -> yaw left (the keyboard handler state), autopilot off; throttle target 50
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    const float yaw0 = world.sub().yaw;
    joy::Raw raw;
    raw.ok = true;
    raw.x = 0;
    raw.y = c.yC;
    raw.z = 30000;
    raw.r = c.rC;
    const World::JoyOptions on{true, true, true};
    world.joystickFrame(raw, c, on, false);  // the first throttle call only stores the position
    const bool firstNone = world.joyTick().throttle == Submarine::kNoThrottle && world.joyTick().x == -768;
    for (int i = 0; i < 25; ++i) {
      world.joystickFrame(raw, c, on, false);
      world.update(0.02f);
    }
    const float yaw1 = world.sub().yaw;
    raw.x = c.xC;
    raw.z = 22937;
    world.joystickFrame(raw, c, on, false);
    world.update(0.02f);
    const int thr = world.sub().throttlePercent();
    const bool engines = world.sub().engines;
    // POV: 90 -> starboard view, centred -> the view before the first press
    raw.pov = 90;
    world.joystickFrame(raw, c, on, false);
    const bool starboard = world.view() == World::View::Starboard;
    raw.pov = -1;
    world.joystickFrame(raw, c, on, false);
    const bool restored = world.view() == World::View::Cockpit;
    // autopilot on + stick moved -> FUN_004c3ec0(1)
    world.setNavPoint(world.subPos().x + 40000, world.subPos().z, 10);
    const bool apOn = world.autopilotOn();
    world.popMessage();
    raw.x = 65535;
    world.joystickFrame(raw, c, on, false);
    world.update(0.02f);
    const bool apOff = apOn && !world.autopilotOn() && world.popMessage() == loadCatalog(*vfs).text(167);
    std::printf("joystick: yaw %.4f -> %.4f, throttle %d\n", yaw0, yaw1, thr);
    const bool sub = CK(firstNone) && CK(std::remainder(yaw1 - yaw0, kTwoPiF) < -0.01f) && CK(thr == 50) &&
                     CK(engines) && CK(starboard) && CK(restored) && CK(apOff);
    // PERIPH.DLG: without a device everything is off and grey; with one, rudder on switches the stick on (FUN_004cf3b0)
    FrontEnd fe(*vfs);
    fe.saveDir = dir;
    fe.loadOptions();
    const bool noDev = !fe.joyOpts.stick && !fe.joyOpts.rudder;
    fe.jumpTo(FrontEnd::State::Options);
    fe.pressButton(1);
    const bool greyed = CK(fe.debugDisabled(20)) && CK(fe.debugDisabled(21)) && CK(!fe.debugChecked(20));
    fe.pressButton(61);
    FrontEnd fd(*vfs);
    std::filesystem::remove(dir / "sarac.cfh");
    fd.saveDir = dir;
    fd.joyCaps = {true, true, true, false};
    fd.loadOptions();  // first start (+0x5D): stick, rudder and throttle on (FUN_004719c0)
    const bool firstStart = fd.joyOpts.stick && fd.joyOpts.rudder && fd.joyOpts.throttle && !fd.joyOpts.ff;
    fd.jumpTo(FrontEnd::State::Options);
    fd.pressButton(1);
    auto clickBox = [&](FrontEnd& f, int id) {
      int x, y, ww, hh;
      if (!f.debugWidgetRect(id, x, y, ww, hh)) return false;
      f.click(x + 4, y + 4);
      return true;
    };
    const bool stickOff = clickBox(fd, 20) && !fd.joyOpts.stick && !fd.joyOpts.rudder && !fd.debugChecked(30) &&
                          fd.debugDisabled(21) && fd.debugDisabled(31);
    const bool rudderOn = clickBox(fd, 30) && fd.joyOpts.rudder && fd.joyOpts.stick && fd.debugChecked(20) &&
                          !fd.debugDisabled(21);
    fd.pressButton(60);  // Ok: sarac.cfh +0x41 = 1, +0x45 = 0
    std::vector<uint8_t> cfg;
    {
      std::ifstream cf(dir / "sarac.cfh", std::ios::binary);
      cfg.assign(std::istreambuf_iterator<char>(cf), std::istreambuf_iterator<char>());
    }
    const bool stored = cfg.size() == 0x9B && cfg[0x3D] == 1 && cfg[0x41] == 1 && cfg[0x45] == 0;
    // calibration (FUN_0040d7e0): Return stores left / right / centre; a wrong order shows text 605 and reloads
    fd.jumpTo(FrontEnd::State::Options);
    fd.pressButton(1);
    fd.joyRaw.ok = true;
    fd.pressButton(31);
    const bool calibOn = fd.calibrating() == 2;
    for (int r : {1000, 60000, 30000}) { fd.joyRaw.r = r; fd.key(13); }
    const bool rudderCal = fd.calibrating() == 0 && fd.joyCalib.rMin == 1000 && fd.joyCalib.rMax == 60000 &&
                           fd.joyCalib.rC == 30000 && fd.okBox().empty();
    fd.pressButton(31);
    for (int r : {60000, 1000, 30000}) { fd.joyRaw.r = r; fd.key(13); }
    const bool rudderBad = fd.questionOpen() && fd.okBox() == fd.catalog().text(605) && fd.joyCalib.rMin == 1000;
    fd.key(13);
    // stick: buttons 1..4 press / release per step, any key ends without saving
    fd.pressButton(21);
    const int pts[3][2] = {{100, 200}, {65000, 64000}, {32000, 33000}};
    for (const auto& p : pts) {
      fd.joyRaw.x = p[0]; fd.joyRaw.y = p[1]; fd.joyRaw.buttons = 1; fd.calibFrame();
      fd.joyRaw.buttons = 0; fd.calibFrame();
    }
    const bool stickCal = fd.calibrating() == 0 && fd.joyCalib.xMin == 100 && fd.joyCalib.yMax == 64000 &&
                          fd.joyCalib.xC == 32000;
    joy::Calib back;
    const bool saved = joy::loadCalib(dir / "periph.cfh", back) && back.xC == 32000 && back.rMin == 1000;
    // A182: the stick calibration ends on character / F / navigation keys (types 2/3), not on modifiers
    constexpr int kSc = 0x40000000;
    fd.pressButton(21);
    const bool calib1 = fd.calibrating() == 1;
    for (int k : {kSc | 225, kSc | 224, kSc | 57, kSc | 72, kSc | 83, kSc | 70}) fd.key(k);  // Shift, Ctrl, Caps..
    const bool modKeep = fd.calibrating() == 1;
    fd.key(kSc | 82);  // cursor up (scancode table 0x5B2F10: 0x48)
    const bool navAbort = fd.calibrating() == 0;
    const bool keyTable = joy::calibAbortKey('a') && joy::calibAbortKey(27) && joy::calibAbortKey(13) &&
                          joy::calibAbortKey(0x7F) && joy::calibAbortKey(kSc | 58) && joy::calibAbortKey(kSc | 69) &&
                          joy::calibAbortKey(kSc | 93) && !joy::calibAbortKey(kSc | 231) && !joy::calibAbortKey(kSc | 101);
    const bool dialog = CK(noDev) && CK(greyed) && CK(firstStart) && CK(stickOff) && CK(rudderOn) && CK(stored) &&
                        CK(calibOn) && CK(rudderCal) && CK(rudderBad) && CK(stickCal) && CK(saved) && CK(calib1) &&
                        CK(modKeep) && CK(navAbort) && CK(keyTable);
    std::filesystem::remove_all(dir);
    // A180: a gamepad in the XInput layout (sticks, both triggers on Z, right stick X = rudder, D-pad POV)
    joy::Pad pad;
    const joy::Raw rest = joy::fromPad(pad);
    pad.lx = -32768; pad.ly = 32767; pad.rx = 16384; pad.lt = 32767; pad.up = pad.right = true;
    pad.button[0] = pad.button[9] = true;
    const joy::Raw moved = joy::fromPad(pad);
    pad.lt = 0; pad.rt = 32767; pad.up = pad.right = false; pad.down = true;
    const joy::Raw rt = joy::fromPad(pad);
    const bool gamepad = rest.ok && rest.x == 32768 && rest.z == 32767 && rest.pov == -1 && rest.buttons == 0 &&
                         moved.x == 0 && moved.y == 65535 && moved.r == 49152 && moved.z == 65535 && moved.pov == 45 &&
                         moved.buttons == 0x201 && rt.z == 0 && rt.pov == 180;
    // A183: the DirectInput spring of FUN_0044cb00 and (A184, own addition) the rumble mix
    const bool spring = joy::kFfSpring.coefficient == 1000 && joy::kFfSpring.saturation == 10000 &&
                        joy::kFfSpring.deadBand == 0;
    joy::Rumble rum;
    uint16_t lo = 0, hi = 0;
    rum.start(0x1, 0);     // slow: sine 1000, infinite -> high motor
    rum.start(0x1000, 0);  // heavy torpedo: custom [0, 20000, 60000, 60000, 0] / 100 ms, 500 ms -> low motor
    rum.levels(150, lo, hi);  // sample 1..2 = 10000 (clipped) -> full
    const bool mix1 = hi == 6553 && lo == 65535 && rum.running(0x1000);
    rum.levels(350, lo, hi);  // between sample 3 (60000 -> 10000) and sample 4 (0) at 400 ms: half way -> 5000
    const bool mix2 = lo == 32767;
    rum.levels(500, lo, hi);  // finished: dropped, the slow effect stays
    const bool mix3 = lo == 0 && hi == 6553 && !rum.running(0x1000) && rum.running(0x1);
    rum.start(0x1, 300);  // continuous: already running, the start time stays
    rum.stop(0x1);
    rum.levels(600, lo, hi);
    const bool mix4 = lo == 0 && hi == 0 && !rum.running(0x1);
    // square 0x80 (destroyed): 800 ms, magnitude 7000 + offset 1000, attack 5 ms from 9000, fade 10 ms to 0
    const joy::FfEffect& die = *joy::ffEffect(0x80);
    const bool env = joy::rumbleLevel(die, 0) == 9000 && joy::rumbleLevel(die, 400) == 8000 &&
                     joy::rumbleLevel(die, 795) == 4000 && joy::rumbleLevel(die, 800) == -1;
    const bool ffRest = CK(gamepad) && CK(spring) && CK(mix1) && CK(mix2) && CK(mix3) && CK(mix4) && CK(env);
    joystickOk = CK(derived) && CK(axes) && CK(invRudder) && CK(throttle) && CK(pov) && CK(file) && CK(sub) && CK(dialog) &&
                 CK(ffRest);
  }
  if (section({"winch"})) {
    // K (FUN_00534cc0) only in the cockpit view; display = winch camera with the green cross (FUN_0043b350); a click
    // fires the kingpin (FUN_005385e0 / FUN_00538930), which flies out, comes back and is removed (FUN_00525550)
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.setView(World::View::External);
    world.update(0.02f);
    world.toggleWinch();
    const bool outside = CK(!world.winchOn());
    world.setView(World::View::Cockpit);
    world.toggleWinch();
    const bool on = CK(world.winchOn()) && CK(world.helpTopic() == "TOWING");
    std::vector<uint16_t> fb(640 * 480, 0);
    world.setMouse(320, 240);
    world.draw(fb.data());
    int ax = 0, ay = 0;
    world.winchAim(ax, ay);
    int green = 0;
    for (uint16_t v : fb) green += v == 0x0640;
    const bool display = CK(ax == 1 && ay == -1) && CK(green > 40);
    world.beamClick();
    world.draw(fb.data());
    const bool fired = CK(world.kingpinOut()) && CK(world.kingpinDistance() == 200);
    world.toggleWinch();  // refused while the kingpin is out
    const bool stays = CK(world.winchOn());
    int maxDist = 0;
    for (int i = 0; i < 3000 && world.kingpinOut(); ++i) {
      world.update(0.02f);
      maxDist = std::max(maxDist, world.kingpinDistance());
    }
    const bool flew = CK(maxDist > 1000 && maxDist <= 3020) && CK(!world.kingpinOut());
    world.toggleWinch();
    const bool off = CK(!world.winchOn());
    // docking device out: docking camera with the same cross; the winch mode retracts it again (FUN_004bef40(1, 0))
    const bool dev = world.toggleDockingDevice();
    std::fill(fb.begin(), fb.end(), uint16_t(0));
    world.draw(fb.data());
    int green2 = 0;
    for (uint16_t v : fb) green2 += v == 0x0640;
    // A185: FUN_0043b350 renders the display with the frame stamp + 1, so the sprites set their point
    // lights again with the display's projection and the display is lit by them
    size_t dispLights = 0, mainLights = 0;
    {
      World::Graphics gl;
      gl.lights = true;
      world.setGraphics(gl);
      const Vec3 ahead = world.subPos() + Vec3{std::sin(world.subYaw()), 0, std::cos(world.subYaw())} * 3000.0f;
      world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", ahead, {.frameMs = 200, .sizeCm = 100, .fixedFile = true});
      world.draw(fb.data());
      dispLights = world.displayLightCount();
      mainLights = world.pointLightCount();
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
    }
    world.toggleWinch();
    const bool dockCam = CK(dev) && CK(green2 > 40) && CK(dispLights == 1) && CK(mainLights == 1) &&
                         CK(world.winchOn() && !world.dockingDevice());
    winchOk = CK(outside) && CK(on) && CK(display) && CK(fired) && CK(stays) && CK(flew) && CK(off) && CK(dockCam);
  }
  // FUN_005339c0: the screens opened from the sea keep Movers_Tick as a 200-ms timer - the SARAC moves on, the camera
  // stands (no sea frame), the inputs are reset (FUN_0043eb80); FUN_004ec240 0x16: views now, screens after the sea
  if (section({"seaTimer"})) {
    TestWorld world(*vfs), w2(*vfs);
    for (TestWorld* x : {&world, &w2}) {
      x->setPose(300.5f, 300.5f, 3000, 0, 0);
      x->subAction(SubAction::ThrottleUp, true);
      for (int i = 0; i < 100; ++i) x->update(0.02f);
      x->releaseInputs();
    }
    w2.backgroundTick(0.2f);
    w2.backgroundTick(1.0f);
    const Vec3 ref = w2.subPos();
    const Vec3 p0 = world.subPos(), c0 = world.camera().pos;
    world.releaseInputs();
    world.backgroundTick(0.2f);
    const Vec3 p1 = world.subPos(), c1 = world.camera().pos;
    const float moved = std::hypot(p1.x - p0.x, p1.z - p0.z);
    const bool camStill = c1.x == c0.x && c1.y == c0.y && c1.z == c0.z;
    world.backgroundTick(5.0f);  // at most 50 steps of 20 ms (FUN_00499bd0)
    const Vec3 p2 = world.subPos();
    const float capped = std::hypot(p2.x - p1.x, p2.z - p1.z);
    const bool tables = seaDialogCommand(kCmdViewCabin) == SeaDialogCmd::Now &&
                        seaDialogCommand(kCmdSeraphim) == SeaDialogCmd::Now &&
                        seaDialogCommand(kCmdCargoScreen) == SeaDialogCmd::AfterSea &&
                        seaDialogCommand(kCmdRefineryScreen) == SeaDialogCmd::AfterSea &&
                        seaDialogCommand(kCmdThrottleUp) == SeaDialogCmd::None &&
                        seaDialogCommand(kCmdFire) == SeaDialogCmd::None;
    std::printf("sea timer: moved %.1f in 200 ms, %.1f in the capped call, camera still %d\n", moved, capped, camStill);
    const bool same = std::fabs(p2.x - ref.x) < 0.5f && std::fabs(p2.z - ref.z) < 0.5f;  // 5 s count as 1 s
    seaTimerOk = CK(moved > 0) && CK(camStill) && CK(capped > moved) && CK(same) && CK(tables);
  }
  if (section({"cheats"})) {
    // FUN_004730e0 / FUN_00464880 / FUN_00473800 and the debug keys of group 9 (docs/gameplay/17_input.md)
    CheatWords cw;
    FrontEnd fa(*vfs);
    cw.load(*vfs, fa.catalog());
    int credId = -1, dbgId = -1;
    for (size_t i = 0; i < cw.size(); ++i) {
      if (cw.word(i) == "fffwww") credId = cw.id(i);
      if (cw.word(i) == fa.catalog().text(615)) dbgId = cw.id(i);
    }
    auto type = [&](const std::string& t, uint32_t& ms, int step = 100) {
      std::vector<int> ids;
      for (char c : t) { ms += uint32_t(step); for (int id : cw.feed(c, ms)) ids.push_back(id); }
      return ids;
    };
    uint32_t ms = 10000;
    const bool words = CK(cw.size() == 26) && CK(credId == 0x1A) && CK(dbgId == 0xB) &&
                       CK(type("nvxpiyrw", ms) == std::vector<int>{0xB}) && CK(type("xxfffwwwxx", ms) == std::vector<int>{0x1A}) &&
                       CK(type("ffffwww", ms).empty()) &&      // a wrong 4th f restarts at the first f: no match
                       CK(type("fffwww", ms, 2001).empty());  // more than 2000 ms between the characters
    TestWorld world(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.setView(World::View::Cockpit);
    world.update(0.02f);
    auto damage = [&] {
      long sum = 0;
      for (int sl = 0; sl < int(fa.player.ship.defs().size()); ++sl)
        if (const auto* d = fa.player.ship.device(sl)) sum += d->damage;
      return sum;
    };
    const int c0 = fa.player.credits;
    world.cheat(CheatWords::kCredits);  // without the debug flag: nothing
    const bool locked = CK(fa.player.credits == c0) && CK(!world.debugFlag());
    world.cheat(CheatWords::kDebug);
    world.cheat(CheatWords::kCredits);
    const bool credits = CK(world.debugFlag()) && CK(fa.player.credits == 50000000);
    const long d0 = damage();
    world.cheat(CheatWords::kInvulnerable);
    world.cheat(CheatWords::kHitFirst + 1);
    const bool inv = CK(world.invulnerable()) && CK(damage() == d0);
    world.cheat(CheatWords::kInvulnerable);
    world.cheat(CheatWords::kHitFirst + 1);
    const bool hit = CK(!world.invulnerable()) && CK(damage() > d0);
    const int items0 = cargo::itemCount(fa.player);
    world.cheat(CheatWords::kFillCargo);
    int bronnis = 0;
    for (int b = 0; b < int(fa.player.cargo.size()); ++b)
      if (cargo::anchorOf(fa.player, b) == b && fa.player.cargo[size_t(b)] == 0x28) ++bronnis;
    const bool fill = CK(bronnis > 0) && CK(cargo::itemCount(fa.player) == items0 + bronnis);
    world.cheat(CheatWords::kRefineryFast);
    const bool fast = kLevelDelayS[0] == 10 && kLevelDelayS[1] == 60 && kLevelDelayS[4] == 60;
    world.cheat(CheatWords::kRefineryFast);
    const bool slow = kLevelDelayS[1] == 10800 && kLevelDelayS[4] == 86400;
    const int startDelays[5] = {10, 1800, 3600, 5400, 7200};
    std::copy(startDelays, startDelays + 5, kLevelDelayS);  // (other sections)
    // debug keys: jumps to an outpost (ground + 1000), a refinery (100 m west, facing +x), a city side
    world.debugNextOutpost();
    const Outpost& o0 = world.outposts()[0];
    const Vec3 po = world.subPos();
    const bool outpost = CK(po.x == float(o0.x) && po.z == float(o0.z)) &&
                         CK(std::fabs(po.y - world.groundHeight(po.x, po.z) - 1000) < 1);
    world.debugNextRefinery();
    const Refinery& r0 = world.refineries().refineries[0];
    const Vec3 pr = world.subPos();
    const bool refinery =
        CK(pr.x == float(r0.x) - 10000 && pr.z == float(r0.z)) && CK(std::fabs(world.subYaw() - 1.5707963f) < 0.01f);
    world.debugNextStartPlace();
    const bool start = CK(world.debugStartPlace() == 1) && CK(!world.insideObject(world.subPos()));
    std::vector<uint16_t> fb(640 * 480, 0), fb2(640 * 480, 0);
    world.debugNextOutpost();  // the next outpost: its building in view
    world.update(0.02f);
    world.setView(World::View::External);
    world.draw(fb.data());
    world.debugToggleBoxes();
    world.draw(fb2.data());
    int boxPx = 0;
    int groundPx = 0;  // FUN_00539060: ground facet outlines in 0x000C (t257)
    for (size_t i = 0; i < fb.size(); ++i) {
      boxPx += fb2[i] == 0x000E && fb[i] != 0x000E;
      groundPx += fb2[i] == 0x000C && fb[i] != 0x000C;
    }
    std::printf("cheats: %d bronnis, %d box pixels, %d ground outline pixels\n", bronnis, boxPx, groundPx);
    // list box colours (FUN_004b2160 asm 0x4b2190): n = 1 -> RGB(95, 31, 31), n = 4 -> RGB(31, 31, 223)
    const bool boxes = CK(world.debugBoxes()) && CK(boxPx > 100) && CK(groundPx > 100) &&
                       CK(world.debugLinesQueued() == 0) && CK(TestWorld::debugBoxColour(1) == 22755) &&
                       CK(TestWorld::debugBoxColour(4) == 6395) &&
                       CK(TestWorld::debugBoxColour(8) == ((31 >> 3) << 11 | (95 >> 2) << 5 | (31 >> 3)));
    world.cheat(CheatWords::kDestroy);
    for (int i = 0; i < 5; ++i) world.update(0.02f);
    const bool destroyed = CK(world.destroyed()) && CK(world.inCapsule());
    // free with the flag (FUN_004db770 / FUN_0050c9c0 ...): a refinery purchase leaves the credits
    RefineryEconomy eco;
    eco.produced.push_back({0x28, 1, 0});
    FrontEnd ff(*vfs);
    ff.newPlayer();
    Player& pf = ff.player;
    pf.debug = true;
    pf.credits = 0;
    long acc = 0;
    const bool free = CK(reftrade::buyFromRefinery(pf, fa.catalog(), eco, 0, 0, &acc, -1) == 0) && CK(pf.credits == 0 && acc == 0);
    cheatsOk = words && locked && credits && inv && hit && fill && CK(fast) && CK(slow) && outpost && refinery && start &&
               boxes && destroyed && free;
  }
  if (section({"forceFeedback"})) {
    // effect table 0x5C3A18 / creators 0x44c590..0x44ca30, hit direction FUN_004bf7b0
    uint32_t bits = 0;
    for (int i = 0; i < 14; ++i) bits |= joy::ffEffects()[i].bit;
    const joy::FfEffect* mine = joy::ffEffect(0x2000);
    const joy::FfEffect* contact = joy::ffEffect(0x10);
    const bool table = CK(bits == 0x3FFF) && CK(mine && mine->samples[2] == -60000 && mine->sampleCount == 5) &&
                       CK(contact && contact->continuous && contact->kind == joy::FfEffect::SawUp &&
                          contact->periodUs == 142857 && contact->magnitude == 6000) &&
                       CK(!joy::ffEffect(0x80)->continuous && joy::ffEffect(0x80)->durationUs == 800000) &&
                       CK(joy::ffHitDirection(1) == 0 && joy::ffHitDirection(5) == 27000 && joy::ffHitDirection(9) == 4500);
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    auto has = [](const std::vector<World::FfCmd>& v, uint32_t bit, int mode, int dir = -2) {
      for (const World::FfCmd& c : v)
        if (c.bit == bit && c.mode == mode && (dir == -2 || c.dir == dir)) return true;
      return false;
    };
    world.update(0.02f);  // option off: nothing
    const bool off = CK(world.takeFfCmds().empty());
    world.setForceFeedback(true, true);
    world.update(0.02f);  // standing: FUN_004bbd50 starts 1 (v < 60) and stops it again (v == 0)
    const std::vector<World::FfCmd> t1 = world.takeFfCmds();
    const bool slow = CK(has(t1, 1, 1)) && CK(has(t1, 1, 2)) && CK(!(world.ffFlags() & 1));
    world.debugDamageShip(30, 1);
    world.debugDamageShip(60, 5);
    const std::vector<World::FfCmd> t2 = world.takeFfCmds();
    const bool hit = CK(has(t2, 0x100, 1, 0)) && CK(has(t2, 0x200, 1, 27000));
    world.teleportTo(310000, 310000, 10);
    const std::vector<World::FfCmd> t3 = world.takeFfCmds();
    const bool arrived = world.takeTeleportArrival();
    world.teleportFadeDone();
    const bool tele = CK(t3.size() == 2 && t3[0].mode == 0 && has(t3, 0x20, 1)) && CK(arrived) &&
                      CK(!world.takeTeleportArrival()) && CK(has(world.takeFfCmds(), 0x20, 2));
    world.dockRefinery();
    const std::vector<World::FfCmd> t4 = world.takeFfCmds();
    const bool dock = CK(t4.size() == 2 && t4[0].mode == 0 && has(t4, 0x40, 1)) && CK(world.ffFlags() == 0);
    // hull health 25..49 -> 4, below 25 -> 8 (FUN_004bfa90)
    for (int i = 0; i < 400 && world.lifePercent() >= 50; ++i) world.debugDamageShip(8, 1 + i % 6);
    world.takeFfCmds();
    world.update(0.02f);
    const int life = world.lifePercent();
    // original order: at a depth below 4000 m the depth check stops effect 4 again in the same call
    const std::vector<World::FfCmd> t5 = world.takeFfCmds();
    const bool hull = CK(life < 50) && CK(life > 24 ? has(t5, 4, 1) && has(t5, 4, 2) && !(world.ffFlags() & 4)
                                                    : (world.ffFlags() & 8) != 0);
    forceFeedbackOk = CK(table) && CK(off) && CK(slow) && CK(hit) && CK(tele) && CK(dock) && CK(hull);
  }
  // A316: other screen sizes as further lines of the list "Bildschirmauflösung" (graphics options)
  // A319 / A320: the dialogs tell the platform where a scene goes behind them - the login still (replaced by a picture
  // of the platform, the still again with null) and the rendered city
  if (section({"wideBackdrop"})) {
    FrontEnd fe(*vfs);
    fe.renderCity = [](int, std::vector<uint16_t>& b, std::vector<uint8_t>& ids) {
      b.assign(640 * 480, 0x07E0);
      ids.assign(640 * 480, 0);
    };
    fe.jumpTo(FrontEnd::State::MainMenu);
    const bool menu = fe.loginBackdrop() && !fe.cityBackdrop();
    Framebuffer still, scene;
    fe.draw(still);
    const std::vector<uint16_t> red(640 * 480, 0xF800);
    fe.setLoginScene(&red);
    fe.draw(scene);
    fe.setLoginScene(nullptr);
    Framebuffer again;
    fe.draw(again);
    // (20, 460): no widget there - the background shows
    const size_t at = size_t(460) * 640 + 20;
    const bool replaced = scene.px[at] == 0xF800 && still.px[at] != 0xF800 && again.px == still.px;
    fe.jumpTo(FrontEnd::State::CodeName);
    const bool codename = fe.loginBackdrop();
    fe.jumpTo(FrontEnd::State::Options);  // the options show the same still
    const bool options = fe.loginBackdrop() && !fe.cityBackdrop();
    fe.currentCity = 0;
    fe.jumpTo(FrontEnd::State::City);
    const bool city = fe.cityBackdrop() && !fe.loginBackdrop() && fe.cityBackground().size() == 640 * 480 &&
                      fe.cityBackground()[0] == 0x07E0;
    fe.setLoginScene(&red);  // not a login screen: nothing happens
    Framebuffer cityFb;
    fe.draw(cityFb);
    std::printf("wideBackdrop: menu %d replaced %d codename %d options %d city %d (untouched %d)\n", int(menu),
                int(replaced), int(codename), int(options), int(city), int(cityFb.px[at] == 0x07E0));
    wideBackdropOk = CK(menu) && CK(replaced) && CK(codename) && CK(options) && CK(city) && CK(cityFb.px[at] == 0x07E0);
  }

  if (section({"screenOptions"})) {
    const auto dir = tmpDir() / "opensarac_screen_options_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    FrontEnd fe(*vfs);
    fe.saveDir = dir;
    fe.loadOptions();
    fe.screenChoices = {{"1280x720", "1280X720"}, {"1600x900", "1600X900"}, {"1920x1080", "1920X1080"}, {"window", "FENSTER"}};
    std::string saved = "-";
    int savedCount = 0;
    fe.onScreenSaved = [&](const std::string& v) { saved = v; ++savedCount; };
    fe.jumpTo(FrontEnd::State::MainMenu);
    auto clickId = [&](int id) {
      for (int y = 0; y < 480; y += 3)
        for (int x = 0; x < 640; x += 3)
          if (fe.debugHitAt(x, y) == id) { fe.click(x, y); return true; }
      return false;
    };
    const bool toGfx = clickId(3) && clickId(3) && fe.state() == FrontEnd::State::Options;
    fe.click(546, 370);  // arrow of combo 20: the three rows of the original below the box (from y 388, rows of 15),
    const bool opened = fe.comboOpen() == 20;  // with the scroller of the key scheme list beside them
    for (int i = 0; i < 4; ++i) fe.click(550, 425);  // its down arrow: four lines further (the last is shown)
    const bool scrolled = fe.comboOpen() == 20;
    fe.click(445, 425);  // the third row: line 4 + 2 = "FENSTER"
    const bool window = fe.graphics.screen == "window" && fe.graphics.resolution == 1 && fe.comboOpen() == 0;
    fe.click(472, 335);  // size 3: refused at other sizes
    const bool noSize = fe.graphics.size == 5;
    fe.lowerResolution();  // Shift+F8: the stages belong to 640x480
    const bool noStage = fe.graphics.resolution == 1;
    fe.click(546, 370);    // cursor on "FENSTER"; three times Up, Return -> 1280X720
    for (int i = 0; i < 3; ++i) fe.key(0x40000052);
    fe.key(13);
    const bool hd = fe.graphics.screen == "1280x720";
    clickId(82);  // Abbrechen: back to 640x480, nothing stored
    const bool cancelled = fe.graphics.screen.empty() && savedCount == 0;
    clickId(3);
    fe.click(546, 370);  // cursor on 640X480; five times Down -> 1920X1080
    for (int i = 0; i < 5; ++i) fe.key(0x40000051);
    fe.key(13);
    const bool fullHd = fe.graphics.screen == "1920x1080";
    clickId(81);  // Ok: stored
    const bool stored = savedCount == 1 && saved == "1920x1080";
    fe.loadOptions();  // sarac.cfh read again: the size stays (it is not in the file)
    const bool kept = fe.graphics.screen == "1920x1080";
    clickId(3);
    fe.click(546, 370);  // back to the stage 640X240 (cursor on 1920X1080, four times Up)
    for (int i = 0; i < 4; ++i) fe.key(0x40000052);
    fe.key(13);
    const bool stage = fe.graphics.screen.empty() && fe.graphics.resolution == 2;
    clickId(81);
    const bool cleared = savedCount == 2 && saved.empty();
    screenOptionsOk = CK(toGfx) && CK(opened) && CK(scrolled) && CK(window) && CK(noSize) && CK(noStage) && CK(hd) && CK(cancelled) &&
                      CK(fullHd) && CK(stored) && CK(kept) && CK(stage) && CK(cleared);
    std::printf("screenOptions: list %d, window %d, 1280x720 %d, cancel %d, stored %d, kept %d, stage %d\n", opened,
                window, hd, cancelled, stored, kept, stage);
    std::filesystem::remove_all(dir);
  }
  if (section({"options"})) {
    const auto dir = tmpDir() / "opensarac_options_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    FrontEnd fe(*vfs);
    fe.saveDir = dir;
    fe.loadOptions();  // no sarac.cfh: FUN_004271c0 defaults, written (FUN_004274b0)
    bool defaults = fe.audio.level[0] == 12 && fe.audio.level[1] == 12 && fe.audio.level[2] == 12 && fe.audio.on[2] &&
                    fe.graphics.detail == 1 && fe.graphics.objects && fe.graphics.size == 5 && fe.graphics.resolution == 1;
    {
      std::ifstream cf(dir / "sarac.cfh", std::ios::binary);
      std::vector<uint8_t> b((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
      defaults = CK(defaults) && CK(b.size() == 0x9B) && CK(b[0] == 3 && b[0x61] == 0xA8 && b[0x62] == 0x61) &&
                 CK(b[0x97] == 0x9A && b[0x9A] == 0x3F);
    }
    float music = -1;
    fe.onMusicVolume = [&](float v) { music = v; };
    fe.jumpTo(FrontEnd::State::MainMenu);
    auto clickId = [&](int id) {
      for (int y = 0; y < 480; y += 3)
        for (int x = 0; x < 640; x += 3)
          if (fe.debugHitAt(x, y) == id) { fe.click(x, y); return true; }
      return false;
    };
    const bool toOptions = clickId(3) && fe.state() == FrontEnd::State::Options;
    const bool toSound = clickId(2);
    fe.click(460 + 5, 193 + 5);   // bar button 25 -> sound level 8
    fe.click(305 + 5, 240 + 5);   // check box 34 -> music off
    // sound setting combo 16 (DAT_0060f2a8, FUN_00458f40): arrow at 305 + 101, rows from 140 + 21; row 2 "Wichtig"
    fe.click(411, 145);
    fe.click(320, 140 + 21 + 15 + 5);
    const bool important = fe.audio.filter == 1 && fe.comboOpen() == 0;
    const bool flags = Mixer::passes(Sfx::Engine, 0) && !Mixer::passes(Sfx::Engine, 1) &&
                       Mixer::passes(Sfx::Torpedo, 1) && !Mixer::passes(Sfx::Torpedo, 2) &&
                       Mixer::passes(Sfx::Alarm, 2) && Mixer::passes(Sfx::KeyDial, 2) && !Mixer::passes(Sfx::Thumper, 1);
    const bool filterOk = CK(important) && CK(flags);
    const bool changed = fe.audio.level[0] == 8 && !fe.audio.on[1] && music == 0.0f;
    const bool saved = clickId(81) && std::filesystem::exists(dir / "sarac.cfh") &&
                       std::filesystem::file_size(dir / "sarac.cfh") == 0x9B;
    FrontEnd fe2(*vfs);
    fe2.saveDir = dir;
    fe2.loadOptions();
    const bool loaded = fe2.audio.level[0] == 8 && !fe2.audio.on[1] && fe2.audio.filter == 1;
    clickId(2);                   // again: change and cancel
    fe.click(355 + 5, 193 + 5);   // level 1
    clickId(82);
    const bool reverted = fe.audio.level[0] == 8;
    // graphics page (FUN_004ce070): detail combo 2 -> "niedrig" preset, check box 10 (visual effects), bar 33 only at
    // 640x480; saved with Ok; view rectangle FUN_00471320
    const bool toGfx = clickId(3);
    // combo boxes (FUN_005671c0 / FUN_00567850): the arrow (x + 101) opens the list below the label (y + 21, rows of
    // 15), every other widget hidden; a row chooses and closes; the mapping row (13/14) is hidden from the start
    const bool mapHidden = fe.debugHidden(13) && fe.debugHidden(14);
    fe.click(445, 92);   // label: nothing
    const bool labelOnly = fe.comboOpen() == 0 && fe.graphics.detail == 1;
    fe.click(546, 92);   // arrow of combo 2
    const bool opened = fe.comboOpen() == 2 && fe.debugHidden(81) && fe.debugHidden(10);
    fe.click(445, 230);  // (check box 10 hidden: no effect)
    const bool blocked = fe.graphics.visual && fe.comboOpen() == 2;
    fe.click(445, 110);  // row 1 "niedrig": ground on, the rest off, mapping 2x, 640x240
    const bool preset = fe.graphics.detail == 0 && fe.graphics.ground && !fe.graphics.objects && !fe.graphics.visual &&
                        fe.graphics.mapping == 1 && fe.graphics.resolution == 2;
    fe.click(445, 230);  // Visuelle Effekte on
    fe.click(472, 335);  // size 3: refused at 640x240
    const bool refused = fe.graphics.visual && fe.graphics.size == 5;
    const bool closed = fe.comboOpen() == 0 && !fe.debugHidden(81) && fe.debugHidden(14);
    fe.click(546, 370);  // arrow of combo 20, row 3 -> 320x240
    fe.click(445, 420);
    const bool lowRes = fe.graphics.resolution == 3 && fe.comboOpen() == 0;
    fe.click(546, 370);  // open again: Up, Up, Return -> row 1 = 640x480
    fe.key(0x40000052);
    fe.key(0x40000052);
    fe.key(13);
    const bool comboOk = mapHidden && labelOnly && opened && blocked && closed && lowRes && fe.comboOpen() == 0;
    fe.click(472, 335);  // size 3
    const bool sized = fe.graphics.resolution == 1 && fe.graphics.size == 3;
    clickId(81);
    FrontEnd fe3(*vfs);
    fe3.saveDir = dir;
    fe3.loadOptions();
    const bool gLoaded = fe3.graphics.size == 3 && fe3.graphics.visual && !fe3.graphics.objects && fe3.graphics.detail == 0;
    int vx, vy, vw, vh, ux, uy, uw, uh;
    World::viewRect(3, vx, vy, vw, vh);
    World::viewRect(1, ux, uy, uw, uh);
    const bool rect = vx == 64 && vy == 48 && vw == 512 && vh == 384 && ux == 128 && uw == 384 && uh == 288;
    const bool gfxOk = CK(filterOk) && CK(comboOk) && toGfx && preset && refused && sized && gLoaded && rect;
    bool keySetOk = false;
    std::printf("graphics options: page %d preset %d refused %d sized %d loaded %d rect %d\n", toGfx, preset, refused,
                sized, gLoaded, rect);
    // KEY_SET editor (Zusatzgeraete -> Setup, FUN_00462fb0): list 1 with row/column cursor, schemes in combo 2,
    // Default is fixed (a double click first asks for a new scheme, NEW_KEY), the key is taken on its release
    // (FUN_0048fb90), a used key asks (BUG_KEY: Ok clears the other binding), Entf clears, Widerrufe reloads
    const bool toPeriph = clickId(1);
    const bool toKeys = clickId(1);
    const uint16_t grey = uint16_t((150 >> 3) << 11 | (150 >> 2) << 5 | (150 >> 3));
    const bool start = fe.keyScheme() == 1 && fe.keySchemes().size() == 1 && fe.keySchemes()[0] == "Default" &&
                       fe.debugTextColor(4) == grey && fe.debugTextColor(5) == grey;
    int cx = 0, cy = 0;
    fe.debugListCell(1, 1, 2, cx, cy);  // row 2 (Vermindere Schub), Taste 1
    fe.doubleClick(cx, cy);
    const bool askNew = fe.subDialog() == 1 && !fe.capturingKey();
    fe.text("Meins");
    fe.key(13);  // Return: result 1 -> "Meins.kbdv" saved and selected, then the double click again -> capture
    const bool created = fe.keyScheme() == 2 && fe.keySchemes().size() == 2 && fe.keySchemes()[1] == "Meins" &&
                         std::filesystem::exists(dir / "Meins.kbdv") && fe.capturingKey() && fe.subDialog() == 0 &&
                         fe.debugTextColor(4) == 0x17FB;
    fe.captureKey(0x2E, 0);  // C (Kamera-Bildschirm): nothing before the release
    const bool notYet = fe.capturingKey() && fe.keymap.find(0x2E, 0) == kCmdCameraScreen;
    fe.captureKeyUp(0x2E, 0);
    const bool conflict = fe.subDialog() == 3 &&
                          fe.debugSubText(2) == fe.catalog().text(fe.keymap.commands()[kCmdCameraScreen].text);
    fe.subClickId(3);  // Ok: the camera screen loses C
    const bool moved = fe.keymap.find(0x2E, 0) == kCmdThrottleDown && fe.keymap.commands()[kCmdCameraScreen].bind[0].none();
    fe.doubleClick(cx, cy);
    fe.captureKey(0x2F, 0);  // V: free
    fe.captureKeyUp(0x2F, 0);
    const bool freeKey = fe.subDialog() == 0 && fe.keymap.find(0x2F, 0) == kCmdThrottleDown;
    fe.doubleClick(cx, cy);
    fe.captureKey(0x01, 0);  // Esc cancels
    const bool esc = !fe.capturingKey() && fe.keymap.find(0x2F, 0) == kCmdThrottleDown;
    fe.key(0x7F);  // Entf on the cursor cell
    const bool cleared = fe.keymap.commands()[kCmdThrottleDown].bind[0].none() && fe.debugLines(1).size() > 2 &&
                         fe.debugLines(1)[1].find("\t\t") != std::string::npos;
    clickId(5);  // Widerrufe: "Meins" as saved (Default + nothing)
    const bool undone = fe.keymap.find(0x4A, 0) == kCmdThrottleDown && fe.keymap.find(0x2E, 0) == kCmdCameraScreen;
    // list keys: Down moves the row cursor, Right/Left the column cursor over the columns 2 / 3
    fe.key(0x40000051);
    fe.key(0x4000004F);
    fe.key(0x4000004F);  // past column 3: column 2 of the next row
    fe.key(0x7F);
    const bool cursorKeys = fe.keymap.commands()[fe.debugKeyRow(3)].bind[0].none();
    clickId(5);
    // Ok: the selected scheme becomes the setting (DAT_0060f2ed = sarac.cfh +0x65) in memory; PERIPH Abbrechen reads
    // sarac.cfh again (FUN_00427390(1)), PERIPH Ok writes it (FUN_004274b0)
    clickId(6);
    auto fileScheme = [&]() {
      FrontEnd fe4(*vfs);
      fe4.saveDir = dir;
      fe4.loadOptions();
      return fe4.keySchemeName();
    };
    const std::string before = fileScheme();
    const bool inMemory = fe.keySchemeName() == "Meins" && before != "Meins";
    clickId(61);  // PERIPH Abbrechen
    const bool cancelled = fe.keySchemeName() == before;
    clickId(1);   // PERIPH again
    clickId(1);   // Setup: the combo shows the file's scheme again
    fe.comboChoose(2, 1);  // "Meins"
    clickId(6);   // Ok with "Meins"
    clickId(60);  // PERIPH Ok
    FrontEnd fe4(*vfs);
    fe4.saveDir = dir;
    fe4.loadOptions();
    const bool persisted = inMemory && cancelled && fe4.keySchemeName() == "Meins" &&
                           fe4.keymap.find(0x4A, 0) == kCmdThrottleDown;
    std::printf("key set: name in memory %d, PERIPH cancel -> '%s' %d\n", inMemory, fe.keySchemeName().c_str(), cancelled);
    // again: Neu "Zwei" (Ok button), Neu "zwei" -> SCH_EXI, Ok overwrites; Lösche asks (text 85) and deletes
    clickId(1);
    clickId(1);
    const bool reopened = fe.keyScheme() == 2;
    clickId(3);
    fe.text("Zwei");
    fe.subClickId(3);
    const bool second = fe.keyScheme() == 3 && fe.keySchemes().size() == 3 && !fe.capturingKey();
    clickId(3);
    fe.text("zwei.txt");  // other extensions are cut off
    fe.key(13);
    const bool exists = fe.subDialog() == 4;
    fe.subClickId(1);
    const bool over = fe.subDialog() == 0 && fe.keyScheme() == 3;
    clickId(4);
    const bool asked = fe.questionOpen() && fe.okBox() == fe.catalog().text(85);
    fe.answerQuestion(true);
    const bool deleted = !std::filesystem::exists(dir / "Zwei.kbdv") && fe.keySchemes().size() == 2 && fe.keyScheme() == 2;
    // scheme list with a scroller: the slider is held on the press (FUN_0055f990 0x1A, old value +0x60), follows the
    // mouse (event 7); released over the slider the value stays, over the track the drag ends with the old value
    for (int i = 0; i < 12; ++i) {
      clickId(3);
      fe.text("S" + std::to_string(i));
      fe.key(13);
    }
    fe.debugComboOpen(2);
    bool comboDrag = false;
    if (auto csb = fe.debugComboScrollBar()) {
      const int sx = csb->x + csb->width() / 2, f0 = fe.debugComboFirst();
      fe.pressAt(sx, csb->trackY() + csb->thumbCentre());
      const bool held = fe.debugComboFirst() == f0 && fe.comboOpen() == 2;
      fe.mouseMove(sx, csb->trackY() + 1);
      const int top = fe.debugComboFirst();
      csb = fe.debugComboScrollBar();
      fe.release(sx, csb->trackY() + csb->thumbCentre());  // over the slider: kept
      const bool kept = fe.debugComboFirst() == top && fe.comboOpen() == 2;
      csb = fe.debugComboScrollBar();
      fe.pressAt(sx, csb->trackY() + csb->thumbCentre());
      fe.mouseMove(sx, csb->trackY() + csb->trackLen() / 2);
      const int mid = fe.debugComboFirst();
      csb = fe.debugComboScrollBar();
      int ry = -1;
      for (int y = csb->trackY() + csb->trackLen() - 1; y > csb->trackY() && ry < 0; --y)
        if (csb->partAt(sx, y) == Ui::ScrollBar::Below) ry = y;
      fe.release(sx, ry);  // over the track: the value from before the drag
      const bool back = ry >= 0 && mid != top && fe.debugComboFirst() == top && fe.comboOpen() == 2;
      std::printf("key set combo: first %d held %d top %d kept %d mid %d back %d\n", f0, held, top, kept, mid, back);
      comboDrag = held && top == 0 && kept && back;
    }
    fe.key(27);  // Esc closes the list
    clickId(7);
    keySetOk = CK(toPeriph) && CK(toKeys) && CK(start) && CK(askNew) && CK(created) && CK(notYet) && CK(conflict) &&
               CK(moved) && CK(freeKey) && CK(esc) && CK(cleared) && CK(undone) && CK(cursorKeys) && CK(persisted) &&
               CK(reopened) && CK(second) && CK(exists) && CK(over) && CK(asked) && CK(deleted) && CK(comboDrag);
    std::printf("key set: new %d/%d conflict %d moved %d free %d entf %d revert %d cursor %d cfg %d sch_exi %d/%d del %d\n",
                askNew, created, conflict, moved, freeKey, cleared, undone, cursorKeys, persisted, exists, over, deleted);
    std::filesystem::remove_all(dir);
    // Shift+F8 (FUN_00530570): 1 -> 2 only at full size, -> 3 -> 1; Shift+F1 (FUN_004606b0): presets
    bool resKeys = false;
    {
      FrontEnd f2(*vfs);
      f2.graphics.resolution = 1;
      f2.graphics.size = 4;
      f2.lowerResolution();
      const int r1 = f2.graphics.resolution;
      f2.graphics.size = 5;
      f2.lowerResolution();
      const int r2 = f2.graphics.resolution;
      f2.lowerResolution();
      const int r3 = f2.graphics.resolution;
      f2.lowerResolution();
      const int r4 = f2.graphics.resolution;
      f2.graphics.detail = 1;
      f2.toggleDetail();
      const bool low = f2.graphics.resolution == 2 && !f2.graphics.lights && f2.graphics.mapping == 1;
      f2.toggleDetail();
      const bool high = f2.graphics.resolution == 1 && f2.graphics.lights && f2.graphics.mapping == 0;
      resKeys = CK(r1 == 1) && CK(r2 == 2) && CK(r3 == 3) && CK(r4 == 1) && CK(low) && CK(high);
    }
    // FUN_0056d140 / FUN_0056d09d: the scene enlarged without interpolation (rows doubled / 2x2 blocks)
    bool resScene = false;
    {
      TestWorld world(*vfs);
      std::vector<uint16_t> fb(640 * 480);
      World::Graphics g;
      g.visualEffects = false;  // (the floating particles are drawn afterwards at full resolution, FUN_005365c0)
      g.resolution = 3;
      world.setGraphics(g);
      world.setView(World::View::Forward);  // (the cabin picture of F2 is drawn afterwards at full resolution)
      world.draw(fb.data());
      bool blocks = true;
      int distinct = 0;
      for (int y = 0; y < 370; y += 2)  // (below: the mini sonar, drawn at full resolution)
        for (int x = 0; x < 640; x += 2) {
          const uint16_t c = fb[size_t(y) * 640 + x];
          const bool b = fb[size_t(y) * 640 + x + 1] == c && fb[size_t(y + 1) * 640 + x] == c &&
                         fb[size_t(y + 1) * 640 + x + 1] == c;
          blocks = blocks && b;
          if (x > 0 && fb[size_t(y) * 640 + x - 2] != c) ++distinct;
        }
      g.resolution = 2;
      world.setGraphics(g);
      world.draw(fb.data());
      bool rows = true, colsDiffer = false;
      for (int y = 0; y < 370; y += 2)
        for (int x = 0; x < 640; ++x) {
          rows = rows && fb[size_t(y + 1) * 640 + x] == fb[size_t(y) * 640 + x];
          if (x > 0 && fb[size_t(y) * 640 + x] != fb[size_t(y) * 640 + x - 1]) colsDiffer = true;
        }
      std::printf("resolution: %d colour changes in the 320x240 scene\n", distinct);
      resScene = CK(blocks) && CK(distinct > 10) && CK(rows) && CK(colsDiffer);
    }
    // object textures off (FUN_00446d70): only bitmap facets of BigObject decoration (+0x40, FUN_00542a80) in
    // RGB(60, 70, 65), every other bitmap facet stays textured
    bool objTex = false;
    {
      TestWorld world(*vfs);
      std::vector<uint16_t> fb(640 * 480);
      World::Graphics g;  // (decoration only with "visual effects", FUN_00542390)
      world.setView(World::View::External);
      int bestPlain = 0, tOn = 0, tOff = 0, pOn = 0, pOff = 0;
      const float poses[][2] = {{300, 300}, {200, 200}, {400, 250}, {250, 420}, {150, 330}, {350, 150}};
      for (const auto& p : poses) {
        world.setPose(p[0], p[1], 600, 30, -20);
        g.objectTextures = true;
        world.setGraphics(g);
        world.draw(fb.data());
        int t1, p1, t2, p2;
        world.debugFacetCounts(t1, p1);
        g.objectTextures = false;
        world.setGraphics(g);
        world.draw(fb.data());
        world.debugFacetCounts(t2, p2);
        if (p2 > bestPlain || (bestPlain == 0 && &p == &poses[0])) {
          bestPlain = p2; tOn = t1; pOn = p1; tOff = t2; pOff = p2;
        }
      }
      std::printf("object textures: on %d textured / %d plain, off %d textured / %d plain\n", tOn, pOn, tOff, pOff);
      objTex = CK(pOn == 0) && CK(pOff > 0) && CK(tOff > 0) && CK(tOff + pOff == tOn);
    }
    optionsOk = CK(objTex) && CK(resKeys) && CK(resScene) && CK(defaults) && CK(toOptions) && CK(toSound) && CK(changed) && CK(saved) && CK(loaded) && CK(reverted) && CK(gfxOk) && CK(keySetOk);
    std::printf("options: menu %d, sound page %d, changed %d (music gain %.2f), saved %d, loaded %d, cancel reverts %d\n",
                toOptions, toSound, changed, music, saved, loaded, reverted);
  }
  // F4 orbit camera (FUN_0045fb70..FUN_0045fc60, FUN_00456d00): start yaw 0 / pitch 0x37 / distance 2000; key 1 held
  // 1 s -> yaw -250; key 4 -> distance +4000/s up to 20000; key 3 -> down to (r * 14) / 10; only in the F4 view
  if (section({"orbit"})) {
    TestWorld world(*vfs);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    const bool start = world.orbitYaw() == 0 && world.orbitPitch() == 0x37 && world.orbitDist() == 2000;
    world.setOrbitKey(0, true);
    for (int i = 0; i < 50; ++i) world.update(0.02f);  // cockpit view: no effect
    const bool cockpitNone = world.orbitYaw() == 0;
    world.setView(World::View::External);
    for (int i = 0; i < 50; ++i) world.update(0.02f);
    const int yaw1 = world.orbitYaw();
    world.setOrbitKey(0, false);
    world.setOrbitKey(3, true);
    for (int i = 0; i < 300; ++i) world.update(0.02f);
    const int far = world.orbitDist();
    world.setOrbitKey(3, false);
    world.setOrbitKey(2, true);
    for (int i = 0; i < 300; ++i) world.update(0.02f);
    const int nearD = world.orbitDist();
    world.setOrbitKey(2, false);
    // keys 5 / 6 (FUN_0045fc30 / FUN_0045fc60): pitch +/- ms/4; both angles wrap into [-0x400, 0x400) after each step
    world.setOrbitKey(4, true);
    for (int i = 0; i < 50; ++i) world.update(0.02f);
    const int pitchUp = world.orbitPitch();  // 0x37 + 250
    for (int i = 0; i < 150; ++i) world.update(0.02f);
    const int pitchWrap = world.orbitPitch();  // 0x37 + 1000 = 1055 -> 31
    world.setOrbitKey(4, false);
    world.setOrbitKey(5, true);
    for (int i = 0; i < 20; ++i) world.update(0.02f);
    const int pitchDown = world.orbitPitch();  // 31 - 100
    world.setOrbitKey(5, false);
    world.setOrbitKey(0, true);
    for (int i = 0; i < 160; ++i) world.update(0.02f);
    const int yawWrap = world.orbitYaw();  // -250 - 800 = -1050 -> -26
    world.setOrbitKey(0, false);
    world.setOrbitKey(1, true);
    for (int i = 0; i < 10; ++i) world.update(0.02f);
    const int yawBack = world.orbitYaw();  // -26 + 50
    world.setOrbitKey(1, false);
    // FUN_00456d00: minimum (r * 14) / 10, r = object +0x18 (max point distance via the table root FUN_00575e24)
    const int rad = world.objectRadius();
    orbitOk = CK(start) && CK(cockpitNone) && CK(yaw1 == -250) && CK(far == 20000) && CK(nearD == rad * 14 / 10) && CK(rad > 0) &&
              CK(pitchUp == 0x37 + 250) && CK(pitchWrap == 0x37 + 1000 - 0x400) && CK(pitchDown == pitchWrap - 100) &&
              CK(yawWrap == -250 - 800 + 0x400) && CK(yawBack == yawWrap + 50);
    std::printf("orbit camera: start %d, cockpit unaffected %d, yaw after 1 s %d, max distance %d, min distance %d, pitch %d/%d/%d, "
                "yaw %d/%d\n", start, cockpitNone, yaw1, far, nearD, pitchUp, pitchWrap, pitchDown, yawWrap, yawBack);
  }
  // OrbitCamera / PhotoView (game/view_cameras.h) on their own, without a world or game data: the steps of "orbit"
  // and "camera" (keys out of range ignored; the first photo key after a reset does not turn; the key time 0 -> 1)
  // MessageBox (game/world_context.h) without a world: duration and silent flag travel with the popped text
  if (section({"messageBox"})) {
    MessageBox m;
    const bool start = m.text.empty() && m.ms == 3000 && m.nextMs == 3000 && !m.silent && !m.nextSilent;
    m.text = "a";
    m.nextMs = 5000;
    m.nextSilent = true;
    const std::string a = m.pop();
    const bool afterA = a == "a" && m.text.empty() && m.ms == 5000 && m.silent && m.nextMs == 3000 && !m.nextSilent;
    m.text = "b";  // without a duration: the default of the reset
    const std::string b = m.pop();
    const bool afterB = b == "b" && m.ms == 3000 && !m.silent;
    m.nextMs = 7000;  // a duration without text is still handed on
    const std::string c = m.pop();
    const bool afterC = c.empty() && m.ms == 7000;
    messageBoxOk = CK(start) && CK(afterA) && CK(afterB) && CK(afterC);
  }
  // Transports (game/transports.h) without game data: a flat 64 x 64-cell sea, a refinery at (0, 0) facing +z and a
  // destination city with three gates; route points, phase order, cruise height, gate, end and reports
  if (section({"transportShips"})) {
    Terrain ter;
    ter.width = ter.depth = 64;
    ter.a.assign(64 * 64, 0);
    ter.b.assign(64 * 64, 0);
    auto terrain = std::make_unique<Terrain>(ter);
    std::vector<City> cities(4);
    for (int k = 0; k < 3; ++k) {  // SEL_CITY 2..4 far away (no obstacle on the way)
      cities[size_t(k)].name = "Far" + std::to_string(k);
      cities[size_t(k)].cellX = 2;
      cities[size_t(k)].cellZ = 60;
      cities[size_t(k)].cellDX = cities[size_t(k)].cellDZ = 1;
    }
    City& dest = cities[3];  // SEL_CITY 1 (world order index 3)
    dest.name = "Dest";
    dest.cellX = 40;
    dest.cellZ = 10;
    dest.cellDX = dest.cellDZ = 2;
    std::vector<SceneObject> objects(1);
    SceneObject& gateObj = objects[0];
    gateObj.model = nullptr;
    gateObj.pos = {40000, 0, 90000};
    gateObj.city = 3;
    gateObj.hasDock = true;
    gateObj.gates.resize(3);
    for (int k = 0; k < 3; ++k) {
      gateObj.gates[size_t(k)].centre = {40000.0f + 1000.0f * float(k), 3000, 90000};
      gateObj.gates[size_t(k)].normal = {0, 0, 1};
    }
    double clock = 0;
    Catalog cat;
    MessageBox msgs;
    Mixer* mixer = nullptr;
    Submarine sub;
    ShipSystems* ship = nullptr;
    Player* player = nullptr;
    const std::vector<RemoteSubs::View> remote;
    const WorldContext ctx{clock, cat, msgs, mixer, sub, ship, player, terrain, objects, cities, remote};
    Transports tr(ctx);
    std::vector<Refinery> refs(1);  // (0, 0), dir (0, 1024)
    TransportShip t;
    t.refinery = 0;
    t.city = "Nowhere";
    const bool noCity = !tr.planRoute(t, refs[0]);
    t = TransportShip{};
    t.refinery = 0;
    t.city = "Dest";
    const bool planned = tr.planRoute(t, refs[0]);
    // FUN_00550740 on flat ground 0: refinery top 2000, dock (0, 1803, -732), dockPoint = dock - (0, -413, 1109); the third gate
    const bool route = planned && t.citySel == 1 && t.gateObject == 0 && t.gateIndex == 2 &&
                       t.dockPoint == std::array<int, 3>{0, 2216, -1841} &&
                       t.holdPoint == std::array<int, 3>{0, 2216, -3841} && t.gateEnd[0] == 42000 &&
                       t.gateDir == std::array<int, 3>{0, 0, -1024};
    t.id = 7;
    t.net = t.own = true;
    tr.ships.push_back(t);
    const int way = tr.wayMs(7);
    int last = 1, ticks = 0, cruise = -1, mineCalls = 0, minePhaseMin = 99;
    bool ordered = true, docked = false, opened = false, speedOk = true;
    Vec3 prev{};
    int prevPh = 0;
    for (; ticks < 200000 && !tr.ships.empty(); ++ticks) {
      clock += 20.0;
      tr.update(0.02f, refs, [&](size_t i) { ++mineCalls; minePhaseMin = std::min(minePhaseMin, tr.ships[i].phase); });
      if (tr.ships.empty()) break;
      const TransportShip& s = tr.ships[0];
      if (s.phase < last) ordered = false;
      last = s.phase;
      if (s.phase == 3) docked = docked || (s.pos.x == 0 && s.pos.y == 2216 && s.pos.z == -1841);
      if (s.phase == 9 && cruise < 0) cruise = int(s.pos.y);
      if (s.phase == 6 && prevPh == 6) {  // 1805 cm/s over the ground: 36.1 cm per 20 ms
        const float d = std::hypot(s.pos.x - prev.x, s.pos.z - prev.z);
        speedOk = speedOk && d > 35.0f && d < 37.2f;
      }
      if (s.phase == 12 && objects[0].gates[2].mode == 1) opened = true;
      prev = s.pos;
      prevPh = s.phase;
    }
    const bool ended = tr.ships.empty() && std::abs(ticks * 20 - way) <= 40 && tr.out.size() == 1 &&
                       tr.out[0].kind == TransportReportKind::Arrived && tr.out[0].id == 7;
    transportShipsOk = CK(noCity) && CK(route) && CK(way > 6666 + 2000 + 5000 + 2000 + 4000) && CK(ordered) && CK(last == 12) &&
                       CK(docked) && CK(cruise == 22000) && CK(speedOk) && CK(opened) && CK(ended) && CK(mineCalls > 0) &&
                       CK(minePhaseMin >= 4) && CK(tr.hitBy({0, 0, 0}, 0) == -1);
  }
  // flight step (game/flights.h, FUN_00519ca0): 500 cm/s = 10 cm per 20 ms along the axis, the step rounds towards
  // zero on both sides; arrival within the given distance
  if (section({"flightStep"})) {
    Vec3 a{0, 0, 0};
    const bool flying = flightStep(a, {1000, 0, 0}, 500, 299);
    const bool axis = flying && a.x == 10 && a.y == 0 && a.z == 0;
    Vec3 b{0, 0, 0}, c{0, 0, 0};
    flightStep(b, {1000, 0, 1000}, 500, 299);
    flightStep(c, {-1000, 0, -1000}, 500, 299);
    const bool sym = b.x > 0 && b.x < 10 && b.x == b.z && c.x == -b.x && c.z == -b.z;
    Vec3 d{0, 0, 0};
    int steps = 1;
    while (flightStep(d, {1000, 0, 0}, 500, 299) && steps < 1000) ++steps;
    const bool arrived = steps == 71 && d.x == 710;  // 1000 - 10 * 71 = 290 <= 299
    Vec3 e{0, 0, 0};
    flightStep(e, {0, 0, 0}, 500, 0);  // already there: no step
    flightStepOk = CK(axis) && CK(sym) && CK(arrived) && CK(e.x == 0 && e.y == 0 && e.z == 0);
  }
  // WeaponCopies (game/weapon_copies.h) without game data: report catch-up (+10 cm/s per 20 ms tick, mean speed),
  // older reports ignored, hide on contact, launch mark before the copy, lost copy, kingpin ramp, end and owner left
  if (section({"weaponCopies"})) {
    double clock = 0;
    Catalog cat;
    MessageBox msgs;
    Mixer* mixer = nullptr;
    Submarine sub;
    ShipSystems* ship = nullptr;
    Player* player = nullptr;
    std::unique_ptr<Terrain> terrain;
    std::vector<SceneObject> objects;
    std::vector<City> cities;
    std::vector<RemoteSubs::View> remote(1);
    remote[0].station = 7;
    const WorldContext ctx{clock, cat, msgs, mixer, sub, ship, player, terrain, objects, cities, remote};
    bool touch = false;
    int bubbles = 0, places = 0;
    std::vector<int> blasts;
    WeaponCopies::Hooks hk;
    hk.model = [](const std::string&) { return nullptr; };
    hk.kingpinMoves = []() { return std::shared_ptr<MoveState>(); };
    hk.touches = [&](const WeaponCopy&) { return touch; };
    hk.bubble = [&](const Vec3&) { ++bubbles; };
    hk.explosion = [&](WeaponType type, const Vec3&) { blasts.push_back(toByte(type)); };
    hk.placeKingpin = [&](KingpinCopy&) { ++places; };
    WeaponCopies wc(ctx, hk);
    RemoteWeapons r{7, 1000, 100, {{WeaponType::LightTorpedo, 4, {0, 0, 0}, {0, 0, 1}, 3000, 6000}}};
    wc.launcherShotFrom(7, WeaponType::HeavyTorpedo, 9, true, false);  // 0xAE before the copy exists
    const bool marked = wc.marks.size() == 1;
    wc.sync({r});
    // 5 catch-up ticks: speed 3010..3050, each tick 60 cm (mean speed * 20 / 1000)
    const bool caught = wc.list.size() == 1 && wc.list[0].speed == 3050 && wc.list[0].pos.z == 300 && !wc.list[0].hidden;
    RemoteWeapons old = r;
    old.netTime = 500;
    old.steps[0].pos = {0, 0, 50000};
    wc.sync({old});
    const bool ignored = wc.list[0].pos.z == 300;
    touch = true;
    wc.update();
    const bool hidden = wc.list[0].hidden;
    touch = false;
    r.netTime = 2000;
    r.ageMs = 0;
    r.steps.push_back({WeaponType::HeavyTorpedo, 9, {0, 0, 0}, {1, 0, 0}, 1000, 9000});
    KingpinStep ks;
    ks.id = 3;
    ks.speed = 200;
    ks.dist = 800;
    r.kingpin = ks;
    wc.sync({r});
    const bool shown = wc.list.size() == 2 && !wc.list[0].hidden && wc.list[1].launched && wc.list[1].aimed &&
                       wc.kingpins.size() == 1 && places == 1;
    wc.update();  // kingpin: speed 205, distance + (205 + 200) / 2 * 20 / 1000 = 4
    const bool ramp = wc.kingpins[0].speed == 205 && wc.kingpins[0].dist == 804 && places == 2;
    // torpedo copies leave a bubble every 100 ms while shown: one in the catch-up (5 ticks), then one each
    for (int k = 0; k < 5; ++k) wc.update();
    const bool trail = bubbles == 3 && wc.bubbles == 3;
    wc.ended(7, WeaponType::LightTorpedo, 4, {0, 0, 0});
    const bool end = wc.list.size() == 1 && blasts == std::vector<int>{1};
    clock += WeaponCopies::kLostMs + 1;
    wc.sync({});
    const bool lost = wc.list.empty() && wc.kingpins.empty() && wc.lastNet.empty();
    wc.sync({r});
    wc.ownerLeft(7);
    const bool left = wc.list.empty() && blasts == std::vector<int>{1, 1, 2} && wc.explosions == 3;
    weaponCopiesOk = CK(marked) && CK(caught) && CK(ignored) && CK(hidden) && CK(shown) && CK(ramp) && CK(trail) && CK(end) &&
                     CK(lost) && CK(left);
  }
  // SonarDisplay (game/sonar_display.h) without game data: keys, render only when due (> 0x200 ms), the blit at the
  // display rectangle, the row wobble with artifact noise (first and last row stay), the second view's own state
  if (section({"sonarDisplay"})) {
    SonarDisplay s;
    int ranges[4];
    for (int& r : ranges) { r = s.range; s.cycleRange(); }
    bool views = true;
    const bool expRelief[4] = {true, false, false, true}, expCircles[4] = {false, true, false, true};
    for (int i = 0; i < 4; ++i) {
      s.cycleView();
      views = views && s.relief == expRelief[i] && s.circles == expCircles[i];
    }
    int renders = 0;
    auto render = [&]() {
      ++renders;
      s.pix.assign(size_t(s.width) * size_t(s.height), 0);
      for (int y = 0; y < s.height; ++y)
        for (int x = 0; x < s.width; ++x) s.pix[size_t(y * s.width + x)] = uint16_t(y * 256 + x + 1);
    };
    std::vector<uint16_t> fb(640 * 480, 0);
    s.draw(fb.data(), 1000, render);
    s.draw(fb.data(), 1000 + 0x200, render);  // not due yet
    const bool due = renders == 1 && s.last == 1000;
    bool blit = true;
    for (int y = 0; y < s.height; ++y)
      for (int x = 0; x < s.width; ++x) blit = blit && fb[size_t(s.top + y) * 640 + s.left + x] == uint16_t(y * 256 + x + 1);
    const bool outside = fb[size_t(s.top) * 640 + s.left - 1] == 0;
    s.noise = 21;  // (21 - 2) / 8 + 1 = 3: random -3..3 on top of the sine
    const uint32_t rng0 = s.rng;
    std::fill(fb.begin(), fb.end(), 0);
    s.draw(fb.data(), 1000 + 0x200, render);
    int shifted = 0;
    for (int y = 1; y < s.height - 1; ++y) shifted += fb[size_t(s.top + y) * 640 + s.left + 5] != uint16_t(y * 256 + 6);
    uint32_t r = rng0;
    for (int y = 1; y < s.height - 1; ++y) r = r * 0x343fdu + 0x269ec3u;
    const bool wobble = fb[size_t(s.top) * 640 + s.left + 5] == 6 &&
                        fb[size_t(s.top + s.height - 1) * 640 + s.left + 5] == uint16_t((s.height - 1) * 256 + 6) &&
                        shifted > s.height / 2 && s.rng == r;
    s.noise = 0;
    // second view: own picture and time, the cockpit state comes back unchanged
    const std::vector<uint16_t> mainPix = s.pix;
    s.drawMiniAt(fb.data(), 535, 375, 100, 100, 1000 + 0x200, render);  // first picture of the view (time -1e9)
    const int afterMini = renders;
    s.drawMiniAt(fb.data(), 535, 375, 100, 100, 1000 + 0x200, render);  // same rectangle, not due
    s.drawMiniAt(fb.data(), 300, 200, 80, 60, 1000 + 0x200, render);    // moved: at once
    const bool mini = afterMini == 2 && renders == 3 && s.pix == mainPix && s.left == 512 && s.top == 302 &&
                      s.width == 112 && s.height == 94 && s.last == 1000 && s.miniPix.size() == 80 * 60 &&
                      (s.miniRect == std::array<int, 4>{300, 200, 80, 60}) && fb[200 * 640 + 300] == 1;
    int stamped = 0;
    bool coords = true;
    s.textRenderer = [&](std::vector<uint16_t>& b, int bw, int bh, int x, int y, const std::string& t, uint16_t, bool) {
      ++stamped;
      coords = coords && &b == &s.pix && bw == 112 && bh == 94 && x == 10 && y == 20 && t == "A12";
    };
    s.texts = {{512 + 10, 302 + 20, "A12", 0x07E0, false}};
    s.stampTexts();
    sonarDisplayOk = CK(ranges[0] == 25000) && CK(ranges[1] == 50000) && CK(ranges[2] == 100000) && CK(ranges[3] == 25000) &&
                     CK(views) && CK(due) && CK(blit) && CK(outside) && CK(wobble) && CK(mini) && CK(stamped == 1) && CK(coords);
  }
  // SpriteEffects (game/sprite_effects.h) without game data: no file -> no sprite; one frame per frameMs in 20 ms
  // ticks, gone after the last frame; the chain point of a light sprite at its 400 ms frame (not for clouds); rise,
  // drift and speed; an emitter draws its offsets and next time from the given rand; a burst sprite asks the world
  if (section({"spriteEffects"})) {
    auto none = Vfs::empty();
    SpriteEffects s(*none);
    const bool missing = s.spawn("OBJECT\\EXPL\\EXPL.BI", {}, {.frameMs = 100}, true) == nullptr && s.list.empty() &&
                         s.anim("OBJECT\\EXPL\\EXPL.BI") == nullptr;
    BiAnim six;
    six.size = 100;
    six.frames.resize(6);
    MsRand rnd;
    SpriteEffect light{&six, {0, 0, 0}, 100, 0, 0};
    light.light = true;
    light.emit = SpriteEffect::Emit::None;
    SpriteEffect cloud = light;
    cloud.cloudClass = true;
    cloud.pos = {1000, 0, 0};
    cloud.maxSpeed = 2500;
    cloud.inc = 1000;
    SpriteEffect drift{&six, {0, 0, 0}, 200, 0, 0};
    drift.emit = SpriteEffect::Emit::None;
    drift.rise = 2048;  // 2 cm per tick
    drift.drift = {3, 0, -1};
    s.list = {light, cloud, drift};
    std::vector<Vec3> chain;
    int ticks = 0, lightGone = 0, chainTick = -1;
    float cloudY = 0;
    for (; ticks < 100 && !s.list.empty(); ++ticks) {
      const size_t before = s.list.size();
      s.tick(rnd, chain, nullptr);
      if (chainTick < 0 && !chain.empty()) chainTick = ticks + 1;
      if (ticks == 4) cloudY = s.list.size() > 1 ? s.list[1].pos.y : -1;
      if (s.list.size() < before && !lightGone) lightGone = ticks + 1;
    }
    // 6 frames of 100 ms = 30 ticks for light and cloud, 6 of 200 ms = 60 ticks for the drifting one (integer ms)
    const bool frames = lightGone == 30 && ticks == 60 && chain.size() == 1 && chainTick == 20 && chain[0].x == 0;
    // FUN_0052c370: speed += inc while below the maximum (1000, 2000, 3000, then kept), y += speed * 20 / 1000
    const bool rising = cloudY == 20 + 40 + 60 + 60 + 60;
    s.list = {drift};
    for (int k = 0; k < 10; ++k) s.tick(rnd, chain, nullptr);
    const bool moved = s.list.size() == 1 && s.list[0].pos.x == 30 && s.list[0].pos.y == 20 && s.list[0].pos.z == -10;
    // emitter (no cloud file here): three offsets in -s/2..s/2 and the next time 140..200 from the rand
    SpriteEffect smoke{&six, {0, 0, 0}, 100, 60, 0};
    s.list = {smoke};
    MsRand a, b;
    s.tick(a, chain, nullptr);
    for (int k = 0; k < 3; ++k) b.range(-30, 30);
    int next = b.range(140, 200);
    const bool emitter = s.list.size() == 1 && s.list[0].emitMs == next && a.state == b.state;
    s.tick(a, chain, nullptr);
    const bool waits = s.list[0].emitMs == next - 20 && a.state == b.state;
    // further emissions: when the countdown drops below 1, the same draws again (8 rounds)
    int rounds = 0;
    bool again = true;
    for (int left = next - 20; rounds < 8;) {
      s.list[0].ageMs = 0;  // keep the sprite alive
      s.tick(a, chain, nullptr);
      if ((left -= 20) < 1) {
        for (int k = 0; k < 3; ++k) b.range(-30, 30);
        next = b.range(140, 200);
        left = next;
        again = again && s.list[0].emitMs == next;
        ++rounds;
      }
      again = again && a.state == b.state;
    }
    // burst: the world moves its object and ends the sprite on the third tick
    SpriteEffect bu = drift;
    bu.burst = 7;
    s.list = {bu};
    int asked = 0;
    Vec3 seen;
    auto follow = [&](SpriteEffect& e, bool end) { seen = e.pos; return ++asked == 3 || end; };
    for (int k = 0; k < 5; ++k) s.tick(rnd, chain, follow);
    const bool burst = asked == 3 && s.list.empty() && seen.x == 9;
    spriteEffectsOk = CK(missing) && CK(frames) && CK(rising) && CK(moved) && CK(emitter) && CK(waits) && CK(again) && CK(burst);
  }
  // SeaAmbient and DebrisField (game/sea_ambient.h, game/debris_field.h) without game data: particles scattered once
  // in the cube around the camera; ground bubbles: none without visual effects, up to 4 on the ground 3000..6000 cm
  // away, none on ground texture 10, none inside objects (10000 tries), gone beyond 5000 cm, loop -> end with the
  // inherited distance (A166), start -> loop after the flick; debris pieces end at their time, big ones smoke
  if (section({"seaAmbient"})) {
    Terrain ter;
    ter.width = ter.depth = 64;
    ter.a.assign(64 * 64, 0);
    ter.b.assign(64 * 64, 0);
    auto terrain = std::make_unique<Terrain>(ter);
    std::vector<City> cities;
    std::vector<SceneObject> objects;
    double clock = 1000;
    Catalog cat;
    MessageBox msgs;
    Mixer* mixer = nullptr;
    Submarine sub;
    ShipSystems* ship = nullptr;
    Player* player = nullptr;
    const std::vector<RemoteSubs::View> remote;
    const WorldContext ctx{clock, cat, msgs, mixer, sub, ship, player, terrain, objects, cities, remote};
    SceneModel bubl[3];
    for (SceneModel& m : bubl) {
      m.ob.minY = -50;
      m.facetFlick.resize(1);
      m.facetFlick[0].frames.resize(8);
      m.facetFlick[0].ms = -120;  // from the first draw
    }
    int loads = 0;
    bool blocked = false;
    SeaAmbient s(ctx, {[&](const std::string& f) {
                         ++loads;
                         return &bubl[f.find("bubl_b") != std::string::npos ? 0 : f.find("bubl_e") != std::string::npos ? 2 : 1];
                       },
                       [&](const Vec3&) { return blocked; }});
    // particles
    s.scatter(100, 200, 300);
    bool cube = s.particles.size() == 2222 && !s.reset;
    for (const SeaParticle& q : s.particles) {
      cube = cube && std::abs(q.p[0] - 100) <= 0x1000 && std::abs(q.p[1] - 200) <= 0x1000 && std::abs(q.p[2] - 300) <= 0x1000;
      for (int k = 0; k < 8; ++k)
        cube = cube && std::abs(q.ox[k]) >= 8 && std::abs(q.ox[k]) <= 20 && std::abs(q.oy[k]) >= 8 && std::abs(q.oy[k]) <= 20;
    }
    const int p0 = s.particles[0].p[0];
    const uint32_t r0 = s.rng;
    s.scatter(9000, 9000, 9000);  // not reset: unchanged
    const bool once = s.particles[0].p[0] == p0 && s.rng == r0;
    // bubbles
    const Vec3 cam{0, ctx.ground(0, 0) + 400, 0};
    s.updateBubbles(false, cam, 20);
    const bool offNone = s.bubbles.empty() && loads == 0;
    s.updateBubbles(true, cam, 20);
    bool placed = s.bubbles.size() == 4 && loads == 3;
    for (const GroundBubble& b : s.bubbles) {
      const float d = std::hypot(b.in.pos.x - cam.x, b.in.pos.z - cam.z);
      placed = placed && b.kind == 0 && d > 2990 && d < 6010 && std::fabs(b.in.pos.y - (ctx.ground(b.in.pos.x, b.in.pos.z) + 50)) < 0.01f;
    }
    // farther than 5000 cm in 3D: gone in the next frame and replaced (they start 3000..6000 cm away on the ground)
    auto dist3 = [&](const GroundBubble& b) { const Vec3 d = b.in.pos - cam; return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z); };
    for (int k = 0; k < 20; ++k) s.updateBubbles(true, cam, 20);  // not drawn: the start animation never ends
    bool stay = s.bubbles.size() == 4;
    for (const GroundBubble& b : s.bubbles) stay = stay && b.kind == 0 && dist3(b) <= 5000;
    // start -> loop once the flick of 8 x 120 ms from the first draw has shown its last frame (7 * 120 ms later)
    s.bubbles[0].in.flickFirst = {uint32_t(clock) - 7 * 120};
    const Vec3 at0 = s.bubbles[0].in.pos;
    auto at = [&](int kind) -> GroundBubble* {
      for (GroundBubble& b : s.bubbles)
        if (b.kind == kind && b.in.pos.x == at0.x && b.in.pos.z == at0.z) return &b;
      return nullptr;
    };
    s.updateBubbles(true, cam, 20);
    GroundBubble* loop = at(1);
    const bool toLoop = s.bubbles.size() == 4 && loop && !at(0);
    // loop -> end when the drawn distance is below 500; the successor inherits it (A166)
    if (loop) loop->projDist = 400;
    const size_t st = s.starts.size();
    s.updateBubbles(true, cam, 20);
    const bool toEnd = at(2) && at(2)->projDist == 400 && !at(1) && s.starts.size() == st + 1 && s.starts.back().pred == 400;
    // beyond 5000 cm (3D) all go; inside objects no new ones after 10000 tries (2 draws each)
    blocked = true;
    const Vec3 far{90000, cam.y, 0};
    uint32_t r = s.rng;
    s.updateBubbles(true, far, 20);
    for (int k = 0; k < 2 * 10000; ++k) r = r * 0x343FD + 0x269EC3;
    const bool gone = s.bubbles.empty() && s.rng == r;
    // ground texture 10 (a >> 12 == 0xA): the frame ends at the first such try
    blocked = false;
    for (uint16_t& a : terrain->a) a = 0xA000;
    r = s.rng;
    s.updateBubbles(true, cam, 20);
    for (int k = 0; k < 2; ++k) r = r * 0x343FD + 0x269EC3;
    const bool tex10 = s.bubbles.empty() && s.rng == r;
    // debris: ends at its time; a piece bigger than 8000 smokes every rand(140, 200) ms
    DebrisField df;
    MsRand rnd;
    Debris small, big;
    small.end = 1100;
    big.end = 5000;
    big.size = 9000;
    big.pos = {10, 20, 30};
    df.list = {small, big};
    std::vector<int> cloudTicks;
    std::array<int, 3> cloudAt{};
    int ticks = 0, smallGone = -1;
    for (uint32_t now = 1000; now <= 1200; now += 20, ++ticks) {
      df.tick(now, rnd, [&](const std::array<int, 3>& q) { cloudTicks.push_back(ticks); cloudAt = q; });
      if (smallGone < 0 && df.list.size() == 1) smallGone = ticks;
    }
    // the first cloud at once (smoke 0 - 20 < 1), the next when rand(0x8C, 0xC8) has run down below 1
    MsRand ref;
    const int r1 = ref.range(0x8C, 0xC8), next = (r1 - 1) / 20 + 1;
    const bool debris = smallGone == 5 && df.list.size() == 1 && df.list[0].size == 9000 && cloudTicks.size() == 2 &&
                        cloudTicks[0] == 0 && cloudTicks[1] == next && cloudAt[0] == 10 && rnd.state != ref.state;
    df.spawn(nullptr, {}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1000, rnd);  // no model: nothing
    seaAmbientOk = CK(cube) && CK(once) && CK(offNone) && CK(placed) && CK(stay) && CK(toLoop) && CK(toEnd) && CK(gone) &&
                   CK(tex10) && CK(debris) && CK(df.list.size() == 1) && CK(df.models.empty());
  }
  // HarvestList (game/harvest_list.h) without game data: groups in the order Pflanze, Mineral, Fisch, Tier. Ressource,
  // Erz with a blank and a header entry each; window and circular steps; group jumps; held keys every 201 ms;
  // the selected goods id (organic only) and type code (header -> its first item, empty group -> 0xC)
  if (section({"harvestList"})) {
    Catalog cat;
    const char* kinds[] = {"Mineral", "Vegetable", "SmallFish", "Tool", "Vegetable", "Metal", "Meat"};
    for (int i = 0; i < 7; ++i) {
      CatalogItem it;
      it.kind = kinds[i];
      it.id = 100 + i;
      cat.items.push_back(it);
    }
    HarvestList hl;
    hl.build(cat);
    // Pflanze: -1 -1 1 4 | Mineral: -1 -1 0 | Fisch: -1 -1 2 | Tier: -1 -1 6 | Erz: -1 -1 5  (Tool 3 in none)
    const std::vector<int> expList{-1, -1, 1, 4, -1, -1, 0, -1, -1, 2, -1, -1, 6, -1, -1, 5};
    const bool built = hl.list == expList && hl.start[0] == 0 && hl.start[1] == 4 && hl.start[2] == 7 &&
                       hl.start[3] == 10 && hl.start[4] == 13;
    std::vector<int> win = hl.window(3);
    bool windowOk = win == std::vector<int>{0, 1, 2} && hl.visible == 3;
    hl.step(-1);  // cursor 0 -> stays, top wraps to the end
    win = hl.window(3);
    windowOk = windowOk && hl.cursor == 0 && hl.top == 15 && win == std::vector<int>{15, 0, 1};
    for (int k = 0; k < 4; ++k) hl.step(1);  // cursor 1, 2, then the top moves
    windowOk = windowOk && hl.cursor == 2 && hl.top == 1;
    hl.cursor = 2;
    win = hl.window(1);  // fewer rows: cursor clamped
    windowOk = windowOk && hl.cursor == 0 && win.size() == 1;
    hl.window(4);
    hl.top = 15;  // last entry at the top, cursor on the last row: the top wraps forward to 0
    hl.cursor = 3;
    hl.step(1);
    windowOk = windowOk && hl.top == 0 && hl.cursor == 3;
    hl.groupStep(-1);  // 0 -> 4 (Erz)
    const bool groups = hl.group == 4 && hl.top == 13 && hl.cursor == 1;
    // header of Erz selected -> its first item (Metal, code 1); id 0 on a header
    const bool sel1 = hl.selectedCode(cat) == 1 && hl.selectedId(cat) == 0;
    hl.groupStep(1);   // 4 -> 0 (Pflanze)
    hl.step(1);        // first item: Vegetable (index 1)
    const bool sel2 = hl.selectedId(cat) == 101 && hl.selectedCode(cat) == 4;
    hl.step(1);        // Vegetable index 4
    hl.step(1);        // blank of Mineral, the next is the header -> 0xC
    const bool blankNone = hl.selectedCode(cat) == 0xC && hl.selectedId(cat) == 0;
    // a Tool is never selectable by id (not organic)
    Catalog tools;
    CatalogItem tool;
    tool.kind = "Tool";
    tools.items = {tool};
    HarvestList th;
    th.build(tools);
    const bool emptyGroups = th.list.size() == 10 && th.selectedCode(tools) == 0xC && th.selectedId(tools) == 0;
    // held keys: the press steps at once; then every 201 ms (20 ms ticks: the 11th tick); release only by its key
    HarvestList k;
    const bool down = k.press(1, true) && k.held == 1;
    int due = 0, firstDue = -1;
    for (int t = 0; t < 40; ++t)
      if (k.hold(20)) { ++due; if (firstDue < 0) firstDue = t; }
    const bool otherUp = !k.press(-1, false) && k.held == 1;
    const bool up = !k.press(1, false) && k.held == 0 && !k.hold(500);
    harvestListOk = CK(built) && CK(windowOk) && CK(groups) && CK(sel1) && CK(sel2) && CK(blankNone) &&
                    CK(emptyGroups) && CK(down) && CK(firstDue == 10) && CK(due == 3) && CK(otherUp) && CK(up);
  }
  // harvest beam steps (game/harvest_beam.h) without game data: the pull of the beam point (x / z only, 3D test) and
  // the flight of the caught object towards SARAC + 200 forward - 200 up (shifts round towards minus infinity)
  if (section({"harvestBeam"})) {
    Vec3 pt{0, 0, 0};
    const bool first = !beamPullStep(pt, {10000, 500, -5000}) && pt.x == 390 && pt.y == 0 && pt.z == -196;
    int pulls = 1;
    while (pulls < 1000 && !beamPullStep(pt, {10000, 0, -5000})) ++pulls;
    const Vec3 d = Vec3{10000, 0, -5000} - pt;
    const bool reached = pulls < 1000 && std::sqrt(d.x * d.x + d.z * d.z) < 300;
    Vec3 near{100, 0, 100};
    const bool close = beamPullStep(near, {299, 0, 100}) && near.x == 100;
    Vec3 high{0, 0, 0};
    const bool height = !beamPullStep(high, {0, 350, 0}) && high.x == 0 && high.z == 0;  // y counts, but never moves
    const int f[3] = {0, 0, 1024}, u[3] = {0, 1024, 0};
    Vec3 p{0, 0, 5000};
    const bool arrivedAtOnce = flyerStep(p, {0, 0, 0}, f, u);
    const bool step1 = !arrivedAtOnce && p.x == 0 && p.y == -8 && p.z == 5000 - 188;
    int ticks = 1;
    while (ticks < 2000 && !flyerStep(p, {0, 0, 0}, f, u)) ++ticks;
    const float dy = p.y + 200, dz = p.z - 200;
    const bool arrived = ticks < 2000 && std::sqrt(p.x * p.x + dy * dy + dz * dz) < 200;
    // exactly on the limits: 300 is not reached; 209 cm behind the target leaves 200 after the step (not arrived)
    Vec3 edge{0, 0, 0};
    const bool pullEdge = !beamPullStep(edge, {300, 0, 0});
    Vec3 q{0, -200, 409};
    const bool flyEdge = !flyerStep(q, {0, 0, 0}, f, u) && q.z == 400;
    HarvestBeam hb;
    const bool fresh = !hb.on && !hb.lock.on && hb.all.phase == 0 && !hb.flyer.on && !hb.moveHeld[3];
    std::printf("harvestBeam: %d pulls, %d flight ticks\n", pulls, ticks);
    harvestBeamOk = CK(first) && CK(reached) && CK(close) && CK(height) && CK(step1) && CK(arrived) && CK(fresh) && CK(pullEdge) &&
                    CK(flyEdge);
  }
  // DockRun / PlayerDock (game/dock_run.h) without game data: the plan (integer steps towards zero), one step per
  // whole 20 ms, the turn towards minus the gate normal (the renormalisation shortens each step: 2500 ms reach
  // (-971, 0, 324), not (-1024, 0, 0)), no turn without a gate, the frame's angles; the 3000 ms wait
  if (section({"fixmathHelpers"})) {
    // the shared 1024 helpers of core/fixmath.h against the copies the game files carried (FUN_00553290(10),
    // FUN_00553370, FUN_005536d0(10), signed >> 10), bit for bit over a grid of vectors
    auto oldNorm3 = [](int v[3]) {
      const int length = fx::length3(v[0], v[1], v[2]);
      if (length != 0)
        for (int k = 0; k < 3; ++k) v[k] = fx::shiftDiv(v[k], 10, length);
    };
    auto oldCross = [](const int a[3], const int b[3], int out[3]) {
      const int c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - b[0] * a[1]};
      const int length = fx::length3(c[0], c[1], c[2]);
      if (length == 0) {
        out[0] = 0x400;
        out[1] = 0;
        out[2] = 0;
        return false;
      }
      for (int k = 0; k < 3; ++k) out[k] = fx::shiftDiv(c[k], 10, length);
      return true;
    };
    auto oldNorm2 = [](int& x, int& z) {
      const int length = fx::length2(x, z);
      if (length != 0) {
        x = fx::shiftDiv(x, 10, length);
        z = fx::shiftDiv(z, 10, length);
      }
    };
    const int values[] = {-2000, -1500, -1025, -1024, -1023, -513, -100, -7,   -1,  0,  // around 0 and +-1024
                          1,     3,     7,     100,   512,   1023, 1024, 1500, 2000};
    std::vector<fx::Vec3i> vectors;
    for (int x : values)
      for (int y : values)
        for (int z : values)
          if ((x * 7 + y * 3 + z) % 5 == 0) vectors.push_back({x, y, z});
    int mismatches = 0, comparisons = 0;
    for (const fx::Vec3i& v : vectors) {
      fx::Vec3i expected = v, shared = v, sharedArray = v;
      oldNorm3(expected.data());
      fx::norm1024(shared.data());
      fx::norm1024(sharedArray);
      mismatches += int(expected != shared) + int(expected != sharedArray);
      int x = v[0], z = v[2], sharedX = v[0], sharedZ = v[2];
      oldNorm2(x, z);
      fx::norm1024(sharedX, sharedZ);
      mismatches += int(x != sharedX || z != sharedZ);
      const int product = v[0] * v[1] + v[2] * 500;
      mismatches += int((product + ((product >> 31) & 0x3FF)) >> 10 != fx::div1024(product));
      comparisons += 4;
    }
    for (size_t i = 0; i < vectors.size(); i += 3)
      for (size_t j = 0; j < vectors.size(); j += 17) {
        fx::Vec3i expected{}, shared{};
        const bool expectedNonZero = oldCross(vectors[i].data(), vectors[j].data(), expected.data());
        const bool sharedNonZero = fx::cross1024(vectors[i].data(), vectors[j].data(), shared.data());
        mismatches += int(expected != shared || expectedNonZero != sharedNonZero);
        mismatches += int(expected != fx::cross1024(vectors[i], vectors[j]));
        comparisons += 2;
      }
    fixmathHelpersOk = CK(mismatches == 0) && CK(comparisons > 20000) && CK(fx::div1024(-1) == 0) &&
                       CK(fx::div1024(-1024) == -1) && CK(fx::div1024(2047) == 1);
    std::printf("fixmathHelpers: %d comparisons, %d mismatches\n", comparisons, mismatches);
  }

  if (section({"dockRun"})) {
    DockRun d;
    d.to = {2500, 0, -5000};
    const Vec3 gn{1, 0, 0};
    d.plan({0, 0, 0}, 0, 0, 0, &gn);
    const bool plan = d.pos == std::array<int, 3>{0, 0, 0} && d.dpos == std::array<int, 3>{20, 0, -40} &&
                      d.dir == std::array<int, 3>{0, 0, 1024} && d.up == std::array<int, 3>{0, 1024, 0} &&
                      d.ddir == std::array<int, 3>{-8, 0, -8};
    d.advance(19.9);
    const bool none = d.ticks == 0 && d.pos[0] == 0;
    d.advance(20);
    const bool one = d.ticks == 1 && d.pos == std::array<int, 3>{20, 0, -40};
    d.advance(2500);
    float yaw = 0, pitch = 0, roll = 0;
    d.angles(yaw, pitch, roll);
    const bool glide = d.ticks == 125 && d.pos == std::array<int, 3>{2500, 0, -5000} && d.dir == std::array<int, 3>{-971, 0, 324} &&
                       std::fabs(yaw + 1.2487f) < 0.001f && std::fabs(pitch) < 1e-4f && std::fabs(roll) < 1e-4f;
    DockRun s;  // no gate: n = minus the forward row -> the direction stays
    s.to = {0, 0, 2500};
    s.plan({0, 0, 0}, 0.3f, 0, 0, nullptr);
    const std::array<int, 3> dir0 = s.dir;
    s.advance(1000);
    float sy = 0, sp = 0, sr = 0;
    s.angles(sy, sp, sr);
    const bool still = s.ddir == std::array<int, 3>{0, 0, 0} && s.dir == dir0 && std::fabs(sy - 0.3f) < 0.002f;
    PlayerDock pd;
    pd.state = 1;
    pd.waitMs = 3000;
    int ticks = 0;
    while (ticks < 1000 && !pd.waitOver(20)) ++ticks;
    const bool wait = ticks == 149 && pd.state == 0 && pd.waitMs == 0;
    dockRunOk = CK(plan) && CK(none) && CK(one) && CK(glide) && CK(still) && CK(wait);
  }
  // winch rows and tow following (game/winch_tow.h) without game data: the winch rows for aim 0 and +-45 degrees
  // (0x200 of 4096), orthogonal; a towed SARAC 1562 cm away is pulled in (the line shortens by 400 * ms / T per step)
  // and hangs 400 below the tower, reported once
  if (section({"winchTow"})) {
    const int up[3] = {0, 1024, 0}, side[3] = {1024, 0, 0}, fwd[3] = {0, 0, 1024};
    auto near = [](const int* a, int x, int y, int z) { return std::abs(a[0] - x) <= 2 && std::abs(a[1] - y) <= 2 && std::abs(a[2] - z) <= 2; };
    WinchAim w0;
    winchRows(w0, up, side, fwd);
    const bool rest = near(w0.d, 0, -1024, 0) && near(w0.f, 0, 0, 1024) && near(w0.r, 1024, 0, 0);
    WinchAim wy;
    wy.ay = 0x200;
    winchRows(wy, up, side, fwd);
    const bool pitched = near(wy.d, 0, -724, 724) && near(wy.f, 0, 724, 724) && near(wy.r, 1024, 0, 0);
    WinchAim wx;
    wx.ax = 0x200;
    winchRows(wx, up, side, fwd);
    const bool turned = near(wx.r, 724, 724, 0) && near(wx.d, 724, -724, 0) && near(wx.f, 0, 0, 1024);
    auto dot = [](const int* a, const int* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    WinchAim wb;
    wb.ax = -0x150;
    wb.ay = 0x100;
    winchRows(wb, up, side, fwd);
    const bool ortho = std::abs(dot(wb.d, wb.f)) < 4096 && std::abs(dot(wb.d, wb.r)) < 4096 && std::abs(dot(wb.f, wb.r)) < 4096;
    const TowFollow fr = towFollowOfRows({0, 0, 5000}, 0.5f, 0, 0);
    const bool rows = std::abs(fr.a3 - 326) <= 1 && fr.yaw == 0.5f && !fr.attached;
    TowFollow f = towFollowOfRows({0, 0, 1200}, 0, 0, 0);
    const Vec3 tower{0, 1000, 0};
    int steps = 0, reports = 0;
    float firstZ = 0;
    for (; steps < 2000 && !f.attached; ++steps) {
      reports += towFollowStep(f, tower, 0, 0, 0, 20);
      if (steps == 0) firstZ = f.pos.z;
    }
    reports += towFollowStep(f, tower, 0, 0, 0, 20);  // hanging: no second report
    const bool pulled = firstZ < 1200 && firstZ > 1190 && steps == 338 && f.attached && reports == 1 && f.pos.x == 0 && f.pos.y == 600 &&
                        f.pos.z == 0 && f.yaw == 0;
    TowState ts;
    WinchState ws;
    const bool fresh = !ts.towing && !ts.hooked && !ts.pending && ts.follow.empty() && !ws.on && ws.clicks == 0;
    std::printf("winchTow: pulled in after %d steps (first z %.0f)\n", steps, firstZ);
    winchTowOk = CK(rest) && CK(pitched) && CK(turned) && CK(ortho) && CK(rows) && CK(pulled) && CK(fresh);
  }
  // Police net rules (game/police.h boatAt / netMessage / netEscort / enemyCities) without game data: four square
  // cities on flat ground; boat numbering and bounds, the zone test of 0x28 / 0x29, the own station, 0x2A always,
  // the escort pause of 5000 ms, the enemy cities
  if (section({"policeNet"})) {
    Police unbuilt;
    const bool none = unbuilt.boatAt(1, 0) == nullptr;
    Police p;
    std::array<std::array<int, 4>, 4> rects{};
    std::array<std::array<int, 3>, 4> home{};
    for (int c = 0; c < 4; ++c) {
      rects[size_t(c)] = {c * 400000, 0, 200000, 200000};
      home[size_t(c)] = {c * 400000 + 100000, 0, 100000};
    }
    p.build(rects, home, {}, {300, -300, 200, -200, 600, -600}, [](float, float) { return 0.0f; });
    const bool bounds = p.boats().size() == 32 && p.boatAt(1, 0) == &p.boats()[0] && p.boatAt(4, 7) == &p.boats()[31] &&
                        p.boatAt(2, 3) == &p.boats()[11] && !p.boatAt(0, 0) && !p.boatAt(5, 0) && !p.boatAt(1, 8) &&
                        !p.boatAt(1, -1);
    PoliceBoat& b = *p.boatAt(2, 1);
    const Vec3 inZone = b.pos, far{-9e6f, 0, -9e6f};
    const Vec3 at = b.pos + Vec3{500, 0, 0}, dir{1, 0, 0};
    p.netMessage(b, 0, 2, 7, at, dir, 1000, 4, far);  // 0x28 far from its zone: nothing
    const bool farOff = b.state == 0 && b.remote == 0 && b.pos.x != at.x;
    p.netMessage(b, 0, 2, 4, at, dir, 1000, 4, inZone);  // attack on the own station -> the own player
    const bool own = b.state == 2 && b.remote == 0 && b.pos.x == at.x && b.netMs == 1000;
    p.netMessage(b, 1, 0, 4, at, dir, 2000, 4, inZone);  // 0x29 about the own station: own report, ignored
    const bool ignored = b.netMs == 1000;
    p.netMessage(b, 1, 0, 6, at, dir, 3000, 4, far);  // 0x29 far: nothing
    const bool farAttack = b.netMs == 1000 && b.remote == 0;
    p.netMessage(b, 1, 0, 6, at, dir, 3000, 4, inZone);
    const bool attack = b.state == 2 && b.remote == 6 && b.netMs == 3000;
    p.netMessage(b, 2, 0, 6, at, dir, 4000, 4, far);  // 0x2A: wherever the player is
    const bool back = b.state == 3 && b.remote == 0 && b.netMs == 4000;
    p.netEscort(b, 9, at, dir, 8000);  // only 4000 ms after the last change: no
    const bool pause = b.state == 3 && b.netMs == 4000;
    p.netEscort(b, 9, at, dir, 9001);  // > 5000 ms
    const bool escort = b.state == 2 && b.remote == 9 && b.netMs == 9001;
    p.netEscort(b, 9, at, dir, 9500);  // attacking him already: again at once
    const bool again = b.netMs == 9500;
    p.netEscort(b, 3, at, dir, 9600);  // another one within 5000 ms: no
    const bool other = b.remote == 9 && b.netMs == 9500;
    p.netMessage(b, 0, 4, 0, at, dir, 20000, 4, inZone);  // new boat
    p.netEscort(b, 3, at, dir, 90000);  // a new boat is never taken over
    const bool fresh = b.state == 4 && b.remote == 9 && b.netMs == 20000;  // 0x28 state 4 keeps `remote` (FUN_004705a0)
    const auto e1 = Police::enemyCities({false, true, false, false}, 1, 0, 0);
    const auto e2 = Police::enemyCities({}, 1, 0b0100, 0b1111);  // banned everywhere, home 1, beacon of city 3
    const bool enemies = e1 == std::array<bool, 4>{false, true, false, false} &&
                         e2 == std::array<bool, 4>{false, true, false, true};
    policeNetOk = CK(none) && CK(bounds) && CK(farOff) && CK(own) && CK(ignored) && CK(farAttack) && CK(attack) &&
                  CK(back) && CK(pause) && CK(escort) && CK(again) && CK(other) && CK(fresh) && CK(enemies);
  }
  // outpost world side and rules (game/outpost_links.h, game/outposts.h outpostRefusal / outpostKindText) without game
  // data: the refusal (out of order, banned without beacon, capsule), the message once per approach, the savegame entry
  if (section({"outpostLinks"})) {
    const bool refusal = outpostRefusal(0, false, 0, 0) == 1 && outpostRefusal(0, true, 0xF, 0) == 1 &&
                         outpostRefusal(2, false, 0, 0b0010) == 2 && outpostRefusal(2, false, 0b0010, 0b0010) == 0 &&
                         outpostRefusal(2, true, 0, 0b0010) == 0 && outpostRefusal(2, false, 0, 0b1101) == 0 &&
                         outpostRefusal(4, false, 0b0111, 0b1000) == 2 && outpostRefusal(1, false, 0, 0b0001) == 2 &&
                         outpostRefusal(3, false, 0, 0b0011) == 0;
    const bool kinds = outpostKindText(Outpost::SupplyShop) == 47 && outpostKindText(Outpost::Repair) == 282 &&
                       outpostKindText(Outpost::Upgrade) == 283;
    OutpostLinks l;
    const bool once = l.warnOnce(3, "a") && !l.warnOnce(3, "a") && l.warnOnce(3, "b") && l.warnOnce(4, "b") &&
                      !l.warnOnce(4, "b") && l.warned == 4 && l.warnText == "b";
    l.warned = -1;  // left the reach
    const bool again = l.warnOnce(4, "b") && l.pending.outpost == -1 && l.out.empty();
    std::vector<Player::OutpostState> saved;
    Outpost o;
    o.platforms.resize(3);
    o.platforms[1].box = 2;
    recordOutpostBoxes(saved, 5, o);
    o.platforms[2].box = 3;
    recordOutpostBoxes(saved, 7, o);
    recordOutpostBoxes(saved, 5, o);  // replaced, not added
    const bool save = saved.size() == 2 && saved[0].index == 5 && saved[0].boxes == std::vector<int>{0, 2, 3} &&
                      saved[1].index == 7 && saved[1].boxes == std::vector<int>{0, 2, 3};
    outpostLinksOk = CK(refusal) && CK(kinds) && CK(once) && CK(again) && CK(save);
  }
  // refinery world side (game/refinery_links.h) without game data: the lift of the main object (set at once,
  // animated, reversed as in the original, end after exactly 10000 ms) and the sale question at sea (levels 1..5 with
  // level 4 ready 2 s later: asked once when 4 is reached, once per second, not without the home city's right; the
  // question closes after exactly 10000 ms or when another message replaces it)
  if (section({"refineryLinks"})) {
    RefineryLift l;
    l.top = 100;
    const bool atOnce = l.set(true, false, 0) && l.raised && !l.anim && l.y(0, true) == 2100 && !l.set(true, true, 50);
    const bool started = !l.set(false, true, 1000) && l.anim && l.start == 1000 && l.y(6000, true) == 1600 &&
                         l.y(6000, false) == 1100;
    const bool reversed = !l.set(true, true, 6000) && l.start == -3000 && l.y(6000, true) == 2000 &&
                          l.y(7000, true) == 2100 && l.anim && l.y(7001, true) == 2100 && !l.anim;
    RefineryLift l2;
    l2.anim = true;
    l2.start = 5000;
    const bool future = !l2.set(true, true, 4000) && l2.start == 4000;  // start not before now: restarts
    l2.anim = true;
    l2.start = 4000;
    const bool same = !l2.set(false, true, 4000) && l2.start == 4000;  // start == now: restarts too
    const long long now = 1000000;
    std::vector<Refinery> refs(2);
    for (Refinery& r : refs) {
      r.state = 1;
      r.ownerMask = 1;
      for (int lv = 1; lv <= 5; ++lv) {
        RefineryPlace p;
        p.level = lv;
        p.placedS = lv <= 3 ? now - 100000 : lv == 4 ? now - 5400 + 2 : now;
        r.places.push_back(p);
      }
    }
    RefinerySellWatch s;
    s.note(refs, 5, now);  // out of range: nothing
    const bool none = s.checks.empty();
    s.note(refs, 0, now);
    const bool noted = s.checks.size() == 2 && s.checks[0].on && s.checks[0].s == now && !s.checks[1].on;
    const bool quiet = s.tick(refs, 1, now, 0).empty() && s.tick(refs, 1, now + 1, 0).empty() && s.checks[0].s == now + 1;
    const std::vector<int> asks = s.tick(refs, 1, now + 2, 0);
    const bool asked = asks == std::vector<int>{0} && s.checks[0].on && s.tick(refs, 1, now + 2, 0).empty();
    s.ask(0, "Q", 1000);
    const bool open = s.open == 0 && s.endMs == 11000 && s.text == "Q";
    s.tick(refs, 1, now + 3, 10999);
    const bool still = s.open == 0;
    s.replacedBy("Q");
    s.replacedBy("");
    const bool kept = s.open == 0;
    s.tick(refs, 1, now + 4, 11000);
    const bool expired = s.open == -1 && s.answer() == -1;
    s.ask(0, "Q", 20000);
    s.replacedBy("other");
    const bool replaced = s.open == -1;
    s.ask(1, "R", 20000);
    const bool answered = s.answer() == 1 && s.open == -1 && s.answer() == -1;
    RefinerySellWatch s2;  // home city 2 may not buy: no question
    s2.note(refs, 1, now);
    s2.tick(refs, 2, now + 1, 0);
    const bool notHome = s2.tick(refs, 2, now + 2, 0).empty() && s2.tick(refs, 1, now + 3, 0).empty();
    RefinerySellWatch s3;  // once per second: a second already looked at is not looked at again
    s3.tick(refs, 1, now + 2, 0);
    s3.note(refs, 0, now);
    const bool perSecond = s3.tick(refs, 1, now + 2, 0).empty() && s3.tick(refs, 1, now + 3, 0) == std::vector<int>{0};
    Refinery five = refs[0];  // level 5 ready 2 s later: from 4 to 5 is no question (only from below 4)
    for (RefineryPlace& p : five.places) p.placedS = p.level <= 4 ? now - 100000 : now - 7200 + 2;
    const std::vector<Refinery> fives{five};
    RefinerySellWatch s4;
    s4.note(fives, 0, now);
    const bool noFive = s4.checks[0].on && s4.tick(fives, 1, now + 1, 0).empty() && s4.tick(fives, 1, now + 2, 0).empty() &&
                        !s4.checks[0].on;
    refineryLinksOk = CK(atOnce) && CK(started) && CK(reversed) && CK(future) && CK(same) && CK(perSecond) && CK(noFive) && CK(none) && CK(noted) && CK(quiet) &&
                      CK(asked) && CK(open) && CK(still) && CK(kept) && CK(expired) && CK(replaced) && CK(answered) &&
                      CK(notHome);
  }
  // carcass pieces (game/carcass_pieces.h) without game data: the MSVC rand sequence, the pieces of an item (count,
  // variants, the order the random numbers are taken in), a piece falling onto flat ground (drift, sinking, landing on
  // its box with the meat timer) and the blood timer of meat pieces
  if (section({"carcassPieces"})) {
    MsvcRand r0;
    const bool msvc = r0.next() == 41 && r0.next() == 18467 && r0.next() == 6334 && r0.range(7, 7) == 7;
    SceneModel ma, mb, mi;
    for (SceneModel* m : {&ma, &mb, &mi}) {
      m->ob.minX = m->ob.minY = m->ob.minZ = -50;
      m->ob.maxX = m->ob.maxY = m->ob.maxZ = 50;
    }
    CatalogItem it;
    it.id = 64;
    it.place[1] = 1;
    it.place[2] = 4;
    it.place[3] = 3;  // swapped: rand(3, 4)
    std::vector<CarcassPiece> ps;
    int itemCalls = 0;
    const Vec3 at{1000, 2000, 3000};
    spawnCarcassPieces(ps, it, 77, at, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, nullptr, {&ma, &mb}, [&] { ++itemCalls; return &mi; });
    MsvcRand e{77};  // the same order: count, then per piece heading, speed, axis (no box, k < 1 or one variant left)
    const int count = e.range(3, 4);
    bool order = int(ps.size()) == count && itemCalls == 0;
    for (int k = 0; order && k < count; ++k) {
      const CarcassPiece& p = ps[size_t(k)];
      const int a = e.range(0, 0x3FF), hs = e.range(500, 1000), axis = e.range(0, 5);
      order = p.item == &it && p.pos.x == at.x && p.pos.y == at.y && p.pos.z == at.z && p.hs == hs && p.axis == axis &&
              p.hx == int(std::lround(std::sin(a * 2.0 * M_PI / 1024.0) * 1024.0)) && p.variant == (k == 0 ? 0 : 1) &&
              p.model == (k == 0 ? &ma : &mb) && !p.landed && p.vs == 0;
    }
    std::vector<CarcassPiece> boxed;  // with a box: three more numbers per piece; without variants: the item's model
    spawnCarcassPieces(boxed, it, 77, at, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, &ma.ob, {}, [&] { ++itemCalls; return &mi; });
    MsvcRand e2{77};
    const int n2 = e2.range(3, 4);
    const int bx = e2.range(-50, 50), by = e2.range(-50, 50), bz = e2.range(-50, 50);
    const bool inBox = int(boxed.size()) == n2 && itemCalls == n2 && boxed[0].model == &mi && boxed[0].variant == 0 &&
                       boxed[0].pos.x == at.x + float(bx) && boxed[0].pos.y == at.y + float(by) &&
                       boxed[0].pos.z == at.z + float(bz);
    CarcassPiece f;
    f.item = &it;
    f.model = &ma;
    f.pos = {0, 1000, 0};
    f.hs = 1000;
    f.hx = 1024;
    f.hz = 0;
    f.axis = 2;
    int steps = 0;
    for (; steps < 5000 && !f.landed; ++steps) carcassPieceFall(f, [](float, float) { return 0.0f; });
    float low = 1e30f;
    for (int c = 0; c < 8; ++c)
      low = std::min(low, (f.pos + f.side * float(c & 1 ? 50 : -50) + f.up * float(c & 2 ? 50 : -50) +
                           f.dir * float(c & 4 ? 50 : -50)).y);
    const float dl = std::sqrt(f.dir.x * f.dir.x + f.dir.y * f.dir.y + f.dir.z * f.dir.z);
    const bool fell = f.landed && f.timer == 5000 && std::abs(low) < 0.01f && f.vs == -500 && f.hs == 1000 - 5 * 148 &&
                      f.pos.x > 1000 && f.pos.z == 0 && std::abs(dl - 1) < 1e-4f && steps == 148;
    CatalogItem rock;
    rock.id = 10;
    CarcassPiece g = f;
    g.item = &rock;
    g.landed = false;
    g.pos.y = 2000;
    for (int k = 0; k < 5000 && !g.landed; ++k) carcassPieceFall(g, [](float, float) { return 0.0f; });
    const bool stone = g.landed && g.timer == 0;
    CarcassPiece b;
    b.item = &it;
    b.blood = 40;
    b.timer = 5000;
    MsvcRand br{3};
    const bool b1 = !carcassPieceBleeds(b, br) && b.blood == 20 && br.seed == 3;
    MsvcRand bx2{3};
    const int expect = bx2.next() % 501 + 1500 - 500;
    const bool b2 = carcassPieceBleeds(b, br) && b.blood == expect;
    g.blood = 0;
    const bool b3 = !carcassPieceBleeds(g, br) && g.blood == 0;  // not meat
    std::vector<CarcassPiece> three;  // three variants: from k = place[1] on a random one of 1..2
    SceneModel mc;
    spawnCarcassPieces(three, it, 91, at, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, nullptr, {&ma, &mb, &mc}, [&] { return &mi; });
    MsvcRand e3{91};
    const int n3 = e3.range(3, 4);
    bool pick = int(three.size()) == n3;
    for (int k = 0; pick && k < n3; ++k) {
      const int var = k < 1 ? k : e3.range(1, 2);
      e3.next();
      const int hs = e3.range(500, 1000);
      e3.next();
      pick = three[size_t(k)].variant == var && three[size_t(k)].hs == hs;
    }
    bool turns = true;  // one step about each axis: 0/1 dir -/+ side, 2/3 dir +/- up, 4/5 up -/+ side
    for (int ax = 0; ax < 6; ++ax) {
      CarcassPiece q;
      q.item = &rock;
      q.axis = ax;
      q.pos = {0, 1e6f, 0};
      carcassPieceFall(q, [](float, float) { return 0.0f; });
      const float v = ax < 2 ? q.dir.x : ax < 4 ? q.dir.y : q.up.x;
      turns = turns && (ax == 0 || ax == 3 || ax == 4 ? v < -0.07f : v > 0.07f);
    }
    CarcassPiece up5;  // vs 5 -> 0 in the step: already tested (vs < 1)
    up5.item = &rock;
    up5.model = &ma;
    up5.vs = 5;
    up5.axis = 4;
    carcassPieceFall(up5, [](float, float) { return 1000.0f; });
    const bool atZero = up5.landed && up5.vs == 0;
    CarcassPiece sh;  // a box corner 0.5 cm in the ground: lands and is lifted by 0.5
    sh.item = &rock;
    sh.model = &ma;
    sh.pos = {0, 500, 0};
    sh.axis = 5;
    CarcassPiece probe = sh;
    carcassPieceFall(probe, [](float, float) { return -1e9f; });
    float pl = 1e30f;
    for (int c = 0; c < 8; ++c)
      pl = std::min(pl, (probe.pos + probe.side * float(c & 1 ? 50 : -50) + probe.up * float(c & 2 ? 50 : -50) +
                         probe.dir * float(c & 4 ? 50 : -50)).y);
    carcassPieceFall(sh, [&](float, float) { return pl + 0.5f; });
    const bool shallow = sh.landed && std::abs(sh.pos.y - (probe.pos.y + 0.5f)) < 0.01f;
    std::printf("carcassPieces: landed after %d steps at x %.0f, blood restarts at %d\n", steps, f.pos.x, b.blood);
    carcassPiecesOk = CK(msvc) && CK(order) && CK(inBox) && CK(fell) && CK(stone) && CK(b1) && CK(b2) && CK(b3) &&
                      CK(pick) && CK(turns) && CK(atZero) && CK(shallow);
  }
  // animal square index (game/animal_grid.h) without game data: a 4 x 131072 cm wide map; animals land in the square
  // of their centre (clamped at the edges), the 3 x 3 lookup ends at the map, the square question only on a change
  // and inside the map, the type radius
  if (section({"animalGrid"})) {
    std::vector<Animal> as(7);
    const float half = 2 * AnimalGrid::kSquareCm;
    as[0].cx = -half + 10;           as[0].cz = -half + 10;            // square (0, 0)
    as[1].cx = 0;                    as[1].cz = 0;                     // (2, 2)
    as[2].cx = -1;                   as[2].cz = AnimalGrid::kSquareCm; // (1, 3)
    as[3].cx = -half - 50000;        as[3].cz = 9e6f;                  // outside: clamped to (0, 31)
    as[4].cx = 0.5f;                 as[4].cz = 10;                    // (2, 2) after animal 1
    as[5].cx = AnimalGrid::kSquareCm; as[5].cz = AnimalGrid::kSquareCm - 1;  // (3, 2)
    as[6].cx = 9e6f;                 as[6].cz = -half;                 // clamped to (31, 0)
    AnimalGrid g;
    g.build(as, half);
    const bool placed = g.squares.size() == 1024 && *g.at(0, 0) == std::vector<int>{0} &&
                        *g.at(2, 2) == std::vector<int>{1, 4} && *g.at(1, 3) == std::vector<int>{2} &&
                        *g.at(0, 31) == std::vector<int>{3} && *g.at(3, 2) == std::vector<int>{5} && g.at(2, 3)->empty() &&
                        *g.at(31, 0) == std::vector<int>{6};
    const bool edges = !g.at(-1, 0) && !g.at(0, -1) && !g.at(32, 0) && !g.at(0, 32) && g.at(31, 31) &&
                       g.square(-half) == 0 && g.square(-half - 1) == 0 && g.square(-half - AnimalGrid::kSquareCm) == -1 &&
                       g.square(AnimalGrid::kSquareCm - 1) == 2 && g.square(AnimalGrid::kSquareCm) == 3;
    const int a1 = g.askFor(0, 0), a2 = g.askFor(100, 100), a3 = g.askFor(-half + 5, -half + 5);
    const int a4 = g.askFor(0, AnimalGrid::kSquareCm);  // (2, 3): empty, but asked
    const int asked4 = g.asked;
    const int a5 = g.askFor(0, 0), a6 = g.askFor(9e6f, 0);
    const int a7 = g.askFor(-half - AnimalGrid::kSquareCm, AnimalGrid::kSquareCm);  // left of the map: column -1
    const bool ask = a1 == 1 && a2 == -1 && a3 == 0 && a4 == -1 && asked4 == 2 * 32 + 3 && a5 == 1 && a6 == -1 && a7 == -1 &&
                     g.asked == 2 * 32 + 2;
    ObModel box;
    box.minX = -10; box.maxX = 30; box.minY = 0; box.maxY = 100; box.minZ = -70; box.maxZ = 70;
    const bool radius = AnimalGrid::radiusOf(nullptr) == 100 && AnimalGrid::radiusOf(&box) == 70;
    animalGridOk = CK(placed) && CK(edges) && CK(ask) && CK(radius);
  }
  // shared damage rules of hits and blasts (game/blast_rules.h): the bands of FUN_00533320 at their exact limits (int
  // gap: full only below 1; float gap: full up to 0), the shares, the near / far blast of lying mines, the sonic
  // emitter's bands and the damage type of a torpedo
  if (section({"blastRules"})) {
    using namespace blast_rules;
    const bool bands = CK(band(-5) == kFull) && CK(band(0) == kFull) && CK(band(1) == kQuarter) &&
                       CK(band(500) == kQuarter) && CK(band(501) == kEighth) && CK(band(1000) == kEighth) &&
                       CK(band(1001) == kOutside) && CK(bandOf(0.0f) == kFull) && CK(bandOf(0.5f) == kQuarter) &&
                       CK(bandOf(500.0f) == kQuarter) && CK(bandOf(500.5f) == kEighth) && CK(bandOf(1000.0f) == kEighth) &&
                       CK(bandOf(1000.5f) == kOutside);
    const bool shares = CK(share(100, kFull) == 100) && CK(share(100, kQuarter) == 25) && CK(share(100, kEighth) == 12) &&
                        CK(share(100, kOutside) == 0) && CK(share(7, kQuarter) == 1) && CK(share(7, kEighth) == 0);
    const bool third = CK(thirdShare(90, 3999.5f, 4000, 8000) == 90) && CK(thirdShare(90, 4000, 4000, 8000) == 30) &&
                       CK(thirdShare(90, 7999.5f, 4000, 8000) == 30) && CK(thirdShare(90, 8000, 4000, 8000) == 0) &&
                       CK(thirdShare(8, 5000, 4000, 8000) == 2) && CK(mineBlast(90, 4000) == 30) &&
                       CK(mineBlast(90, 8000) == 0) && CK(outpostBoxBlast(90, 1499) == 90) &&
                       CK(outpostBoxBlast(90, 1500) == 30) && CK(outpostBoxBlast(90, 2500) == 0);
    const bool emitter = CK(emitterShare(7500, 20, -300) == 60) && CK(emitterShare(7500, 20, 2500) == 60) &&
                         CK(emitterShare(7500, 20, 2501) == 40) && CK(emitterShare(7500, 20, 5000) == 40) &&
                         CK(emitterShare(7500, 20, 5001) == 20) && CK(emitterShare(7500, 20, 7500) == 20) &&
                         CK(emitterShare(7500, 20, 7501) == 0) && CK(emitterShare(10, 3, 3) == 9) &&
                         CK(emitterShare(10, 3, 4) == 6);
    const bool types = CK(torpedoDamageType(true, WeaponType::LightTorpedo) == DamageKind::Tower) &&
                       CK(torpedoDamageType(true, WeaponType::Harpoon) == DamageKind::Tower) &&
                       CK(torpedoDamageType(false, WeaponType::LightTorpedo) == DamageKind::LightTorpedo) &&
                       CK(torpedoDamageType(false, WeaponType::HeavyTorpedo) == DamageKind::HeavyTorpedo) &&
                       CK(torpedoDamageType(false, WeaponType::ShockTorpedo) == DamageKind::ShockTorpedo) &&
                       CK(torpedoDamageType(false, WeaponType::Harpoon) == DamageKind::Harpoon) &&
                       CK(torpedoDamageType(false, WeaponType::None) == DamageKind::LightTorpedo) &&
                       CK(torpedoDamageType(false, WeaponType{4}) == DamageKind::LightTorpedo);
    blastRulesOk = bands && shares && third && emitter && types;
  }
  // a torpedo's steps around the shared flight (game/torpedoes.h): guided / harpoon, the hold at the launching ship
  // (exactly 50 ticks of 20 ms: own at the front point, police 500 cm ahead of the boat, tower at its start), the aim
  // mode of a chaff roll at its limits, the bubble trail every fifth tick and its point (arithmetic shift)
  if (section({"torpedoSteps"})) {
    Torpedo plain;
    Torpedo harpoon;
    harpoon.netType = WeaponType::Harpoon;
    Torpedo towerHarpoon = harpoon;
    towerHarpoon.tower = 0;
    Torpedo lockedHarpoon = harpoon;
    lockedHarpoon.target = 5;
    Torpedo towerGuided;
    towerGuided.towerGuided = true;
    Torpedo police;
    police.police = 0;
    const bool kinds = CK(!torpedoGuided(plain)) && CK(!torpedoHarpoon(plain)) && CK(torpedoHarpoon(harpoon)) &&
                       CK(!torpedoHarpoon(towerHarpoon)) && CK(torpedoGuided(lockedHarpoon)) &&
                       CK(!torpedoHarpoon(lockedHarpoon)) && CK(torpedoGuided(towerGuided)) && CK(torpedoGuided(police));
    // own guided: 50 ticks at the front point, the 51st flies
    Torpedo own;
    own.target = 2;
    own.pos = {1, 2, 3};
    int held = 0;
    bool atFront = true;
    while (torpedoHold(own, nullptr, Vec3{float(held), 7, 9})) {
      atFront = atFront && own.pos.x == float(held) && own.pos.y == 7;
      ++held;
    }
    const Vec3 after = own.pos;
    const bool ownHold = CK(held == 50) && CK(atFront) && CK(own.ageMs == 1000) &&
                         CK(!torpedoHold(own, nullptr, Vec3{99, 99, 99})) && CK(own.pos.x == after.x) &&
                         CK(!torpedoHold(plain, nullptr, Vec3{5, 5, 5})) && CK(plain.ageMs == 0) && CK(plain.pos.x == 0);
    Torpedo late;
    late.target = 1;
    late.ageMs = 980;
    const bool last = CK(torpedoHold(late, nullptr, {})) && CK(late.ageMs == 1000) && CK(!torpedoHold(late, nullptr, {}));
    // police: 500 cm ahead of the boat with its direction and heading; tower: stays
    PoliceBoat b;
    b.pos = {100, 200, 300};
    b.dir = {1, 0, 0};
    const bool policeHold = CK(torpedoHold(police, &b, Vec3{9, 9, 9})) && CK(police.pos.x == 600) &&
                            CK(police.pos.y == 200) && CK(police.pos.z == 300) && CK(police.dir.x == 1) &&
                            CK(std::fabs(police.yaw - 1.5707964f) < 1e-5f) && CK(police.ageMs == 20);
    towerGuided.pos = {4, 5, 6};
    const bool towerHold = CK(torpedoHold(towerGuided, &b, Vec3{9, 9, 9})) && CK(towerGuided.pos.x == 4) &&
                           CK(towerGuided.pos.z == 6) && CK(towerGuided.dir.z == 0);
    const bool aims = CK(chaffAimMode(0) == 1) && CK(chaffAimMode(19) == 1) && CK(chaffAimMode(20) == 2) &&
                      CK(chaffAimMode(39) == 2) && CK(chaffAimMode(40) == 3) && CK(chaffAimMode(59) == 3) &&
                      CK(chaffAimMode(60) == 4) && CK(chaffAimMode(79) == 4) && CK(chaffAimMode(80) == 5) &&
                      CK(chaffAimMode(100) == 5);
    Torpedo bt;
    std::string due;
    for (int k = 0; k < 11; ++k) due += torpedoBubbleDue(bt) ? '1' : '0';
    Torpedo b79;
    b79.bubbleMs = 79;
    Torpedo b80;
    b80.bubbleMs = 80;
    const bool bubbles = CK(due == "00001000010") && CK(bt.bubbleMs == 20) && CK(!torpedoBubbleDue(b79)) &&
                         CK(b79.bubbleMs == 99) && CK(torpedoBubbleDue(b80)) && CK(b80.bubbleMs == 0);
    Torpedo pt;
    pt.pos = {1000.7f, 50, -20.3f};
    pt.dI[0] = 300; pt.dI[1] = -512; pt.dI[2] = 1024;
    const Vec3 p0 = torpedoBubblePoint(pt);  // back -100: -30000 >> 10 = -30, 51200 >> 10 = 50, -102400 >> 10 = -100
    SceneModel sm;
    sm.ob.minZ = -400;
    pt.model = &sm;
    const Vec3 p1 = torpedoBubblePoint(pt);  // back -500: -150000 >> 10 = -147, 256000 >> 10 = 250, -500
    const bool point = CK(p0.x == 970) && CK(p0.y == 100) && CK(p0.z == -120) && CK(p1.x == 853) && CK(p1.y == 300) &&
                       CK(p1.z == -520);
    torpedoStepsOk = kinds && ownHold && last && policeHold && towerHold && aims && bubbles && point;
  }
  // the outposts' energy gun lasers (game/outpost_lasers.h): the bolt's step to exactly 50000 cm, the aim (reach at its
  // limit, lead, not across the building, none at the muzzle), the guns' switching at 90000 / 90001 cm and the round
  // robin over the proxies with the city's gun flag
  if (section({"outpostLasers"})) {
    Laser l{{0, 0, 0}, {0, 0, 1}, 0};
    int steps = 1;
    while (!laserStep(l, 0.02f) && steps < 1000) ++steps;
    const bool step = CK(steps == 500) && CK(l.travelled == 50000) && CK(l.pos.z == 50000) && CK(l.pos.x == 0);
    Vec3 d;
    const bool reach = CK(laserAim({0, 0, 0}, -100, -100, {0, 0, 50000}, {}, d)) && CK(d.z == 1) &&
                       CK(!laserAim({0, 0, 0}, -100, -100, {0, 0, 50001}, {}, d));
    const bool lead = CK(laserAim({0, 0, 0}, -100, -100, {0, 0, 10000}, {500, 0, 0}, d)) &&
                      CK(std::fabs(d.x - 0.0995037f) < 1e-5f) && CK(std::fabs(d.z - 0.9950372f) < 1e-5f) && CK(d.y == 0);
    const bool across = CK(!laserAim({100, 0, 100}, 0, 0, {-1000, 0, -1000}, {}, d)) &&
                        CK(laserAim({100, 0, 100}, 0, 0, {-1000, 0, 1000}, {}, d)) &&
                        CK(laserAim({100, 0, 100}, 0, 0, {1000, 0, -1000}, {}, d)) &&
                        CK(!laserAim({5, 5, 5}, -100, -100, {5, 5, 5}, {}, d));
    const bool active = CK(gunsActiveAfter(false, 90000.5f)) && CK(!gunsActiveAfter(false, 90001)) &&
                        CK(gunsActiveAfter(true, 90000)) && CK(!gunsActiveAfter(true, 90000.5f)) &&
                        CK(gunsActiveAfter(true, 10));
    RemoteSubs::View v;
    v.guns = 1;
    RemoteSubs::View v8;
    v8.guns = 8;
    const bool flags = CK(laserProxyFlag(RemoteSubs::View{}, 5)) && CK(laserProxyFlag(v, 1)) && CK(!laserProxyFlag(v, 2)) &&
                       CK(laserProxyFlag(v8, 4)) && CK(!laserProxyFlag(v8, 3)) && CK(!laserProxyFlag(v8, 0)) &&
                       CK(!laserProxyFlag(v8, 6));
    std::vector<RemoteSubs::View> pv(4);
    const uint16_t st[4] = {7, 3, 9, 5};
    const uint8_t gn[4] = {1, 1, 0, 1};
    for (int k = 0; k < 4; ++k) { pv[size_t(k)].station = st[k]; pv[size_t(k)].guns = gn[k]; pv[size_t(k)].fresh = k != 3; }
    auto next = [&](int city, int last) { const RemoteSubs::View* n = nextLaserTarget(pv, city, last); return n ? int(n->station) : -1; };
    const bool robin = CK(next(1, 0) == 3) && CK(next(1, 3) == 7) && CK(next(1, 7) == 3) && CK(next(1, 5) == 7) &&
                       CK(next(2, 0) == -1) && CK(next(5, 7) == 9) && CK(next(5, 9) == 3) &&
                       CK(nextLaserTarget({}, 5, 0) == nullptr);
    outpostLasersOk = step && reach && lead && across && active && flags && robin;
  }
  // the contact rules of mines shared by the world and the server (game/mine_sim.h): the reach before the box test
  // (lying: ship radius + 2000, armed depth charge: mine radius + 1999), the box gap that sets it off and the chain
  if (section({"mineContact"})) {
    MineSim lying;
    lying.fixed = true;
    MineSim charge;
    charge.kind = 2;
    charge.timer = 0;
    const bool reach = CK(mineReach(lying, 500, 300) == 2500) && CK(mineReach(charge, 500, 300) == 2299) &&
                       CK(lyingMineReach(0) == 2000) && CK(lyingMineReach(700) == 2700);
    const bool touch = CK(!mineTouches(-1)) && CK(mineTouches(0)) && CK(mineTouches(1999)) && CK(!mineTouches(2000));
    const bool armed = CK(mineArmed(lying)) && CK(mineArmed(charge)) && CK(!mineArmed(MineSim{}));
    mineContactOk = reach && touch && armed && CK(kMineChainCm == 5000);
  }
  // smoke and sparks (game/smoke_trails.h): the puff clock (a puff when the next time falls below 1, nothing once the
  // time is used up), the starts (smoke 1000 ms, sparks 3000 ms, next puff at once) and the smoking objects
  if (section({"smokeTrails"})) {
    PuffClock c;
    const bool idle = CK(!c.tick()) && CK(c.ms == 0) && CK(c.next == 0);
    c.start(100);
    std::string due;
    due += c.tick() ? '1' : '0';                   // 80, -20
    c.next = 41;
    due += c.tick() ? '1' : '0';                   // 60, 21
    due += c.tick() ? '1' : '0';                   // 40, 1
    due += c.tick() ? '1' : '0';                   // 20, -19
    c.next = 30;
    due += c.tick() ? '1' : '0';                   // 0, 10
    due += c.tick() ? '1' : '0';                   // over: unchanged
    const bool clock = CK(due == "100100") && CK(c.ms == 0) && CK(c.next == 10);
    PuffClock last;
    last.start(20);
    const bool end = CK(last.tick()) && CK(last.ms == 0) && CK(!last.tick()) && CK(last.next == -20);
    Smoker sm;
    sm.clock.ms = 1;
    const bool over = CK(!sm.over()) && (sm.clock.ms = 0, CK(sm.over()));
    SmokeTrails t;
    t.startSmoke();
    t.startSparks();
    t.smokeAnimal(5);
    t.smokeBoat(3);
    t.smokeTransport(9);
    const bool starts = CK(t.smoke.ms == 1000) && CK(t.smoke.next == 0) && CK(t.sparks.ms == 3000) && CK(t.sparks.next == 0) &&
                        CK(t.smokers.size() == 3) && CK(t.smokers[0].animal == 5) && CK(t.smokers[0].boat == -1) &&
                        CK(t.smokers[0].transport == 0) && CK(t.smokers[0].clock.ms == 1000) && CK(t.smokers[1].boat == 3) &&
                        CK(t.smokers[1].animal == -1) && CK(t.smokers[2].transport == 9) && CK(t.smokers[2].boat == -1) &&
                        CK(t.smokers[2].clock.next == 0);
    smokeTrailsOk = idle && clock && end && over && starts;
  }
  // bleeding animals (game/animal_bleeds.h): the start (delay, 900000 ms), the hit point (projection onto the forward
  // row >> 10, first nearest z) and the clock tests
  if (section({"animalBleeds"})) {
    const Bleed b = startBleedAt(4, 1000, 2000, 7);
    const bool start = CK(b.animal == 4) && CK(b.next == 3000) && CK(b.end == 901000) && CK(b.point == 7) &&
                       CK(kBleedMs == 900000);
    const bool clock = CK(!bleedDue(b, 3000)) && CK(bleedDue(b, 3001)) && CK(!bleedOver(b, 901000)) && CK(bleedOver(b, 901001));
    const std::vector<std::array<int, 3>> pts = {{0, 0, -300}, {50, 0, 100}, {-50, 0, 100}, {0, 0, 500}};
    const bool point = CK(bleedPoint({0, 0, 1}, {0, 0, 120}, pts) == 1) &&    // 100 first of the two
                       CK(bleedPoint({0, 0, 1}, {900, 0, -250}, pts) == 0) && // the side does not count
                       CK(bleedPoint({0, 0, 1}, {0, 0, 300}, pts) == 1) &&    // a tie (200 to 100 and 500): the first
                       CK(bleedPoint({1, 0, 0}, {480, 0, 0}, pts) == 3) &&    // along x
                       CK(bleedPoint({0, 0, -1}, {0, 0, 280}, pts) == 0) &&   // backwards
                       CK(bleedPoint({0.5f, 0, 0}, {1000, 0, 0}, pts) == 3) &&  // 512 * 1000 >> 10 = 500
                       CK(bleedPoint({0, 0, 1}, {0, 0, -1}, pts) == 1) && CK(bleedPoint({0, 0, 1}, {0, 0, 0}, {}) == -1) &&
                       CK(bleedPoint({0, 1, 0}, {0, 480, 0}, pts) == 3) &&    // along y
                       CK(bleedPoint({0, 0, 0.5f}, {0, 0, -1}, {{0, 0, 0}, {0, 0, -1}}) == 1);  // -512 >> 10 = -1
    const bool valid = CK(bleedPointValid(0, 1)) && CK(!bleedPointValid(1, 1)) && CK(!bleedPointValid(-1, 5)) &&
                       CK(!bleedPointValid(0, 0)) && CK(bleedPointValid(4, 5));
    animalBleedsOk = start && clock && point && valid;
  }
  if (section({"viewCameras"})) {
    OrbitCamera o;
    const bool start = o.yaw == 0 && o.pitch == 0x37 && o.dist == 2000;
    o.setKey(0, true);
    o.setKey(6, true);
    o.setKey(-1, true);
    for (int i = 0; i < 50; ++i) o.step(20, 500);
    const int yaw1 = o.yaw;
    o.setKey(0, false);
    o.setKey(3, true);
    for (int i = 0; i < 300; ++i) o.step(20, 500);
    const int far = o.dist;
    o.setKey(3, false);
    o.setKey(2, true);
    for (int i = 0; i < 300; ++i) o.step(20, 500);
    const int nearD = o.dist;
    o.setKey(2, false);
    o.setKey(4, true);
    for (int i = 0; i < 200; ++i) o.step(20, 500);
    const int pitchWrap = o.pitch;
    o.setKey(4, false);
    o.setKey(5, true);
    for (int i = 0; i < 20; ++i) o.step(20, 500);
    const int pitchDown = o.pitch;
    o.setKey(5, false);
    o.setKey(0, true);
    for (int i = 0; i < 160; ++i) o.step(20, 500);
    const int yawWrap = o.yaw;
    const bool orbit = start && yaw1 == -250 && far == 20000 && nearD == 500 * 14 / 10 && pitchWrap == 0x37 + 1000 - 0x400 &&
                       pitchDown == pitchWrap - 100 && yawWrap == -250 - 800 + 0x400;
    PhotoView p;
    Player::Camera c;  // rows forward (0, 0, 1024), up (0, 1024, 0), side (1024, 0, 0)
    p.reset(&c);
    double t = 1000;
    p.key(PhotoView::PhotoRight, t);
    const bool firstNoTurn = p.f[0] == c.f[0] && p.f[1] == c.f[1] && p.f[2] == c.f[2] && p.lastMs == 1000;
    for (int i = 0; i < 49; ++i) { t += 20; p.key(PhotoView::PhotoRight, t); }
    const double right = std::atan2(double(p.f[0]), double(p.f[2]));
    p.reset(&c);
    const bool cleared = p.lastMs == 0 && p.f[0] == 0 && p.f[2] == 1024;
    for (int i = 0; i < 50; ++i) { p.key(PhotoView::PhotoLeft, t); t += 20; }
    const double left = std::atan2(double(p.f[0]), double(p.f[2]));
    p.reset(&c);
    for (int i = 0; i < 10; ++i) { p.key(PhotoView::PhotoUp, t); t += 20; }
    const double up = std::asin(p.f[1] / 1024.0);
    const int dot = p.f[0] * p.u[0] + p.f[1] * p.u[1] + p.f[2] * p.u[2];
    const int f1 = p.f[1];
    p.reset(nullptr);  // no valid camera: the rows stay, only the key time is cleared
    const bool keep = p.f[1] == f1 && p.lastMs == 0;
    p.key(PhotoView::PhotoDown, 0);
    const bool timeOne = p.lastMs == 1;
    p.otherKey();
    const bool photo = firstNoTurn && right > 0.85 && right < 0.96 && cleared && left < -0.83 && left > -0.96 && up > 0.13 &&
                       up < 0.18 && std::abs(dot) < 1024 * 8 && keep && timeOne && p.lastMs == 0;
    viewCamerasOk = CK(orbit) && CK(photo);
    std::printf("view cameras: orbit yaw %d, distance %d/%d, pitch %d/%d, yaw wrap %d; photo right %.3f left %.3f up %.3f\n",
                yaw1, far, nearD, pitchWrap, pitchDown, yawWrap, right, left, up);
  }
  // Depth / surface damage (FUN_004bc140 / FUN_004bf5d0 / FUN_004bf650 / FUN_004bb100): rates per depth; the SARAC
  // cannot rise above sea + 29500; at the surface 6 damage every 30 ticks (rate 200 per tick > 6000); session gap
  if (section({"depth"})) {
    using W = World;
    const bool rates = W::depthDamageRate(600, 20) == 200 && W::depthDamageRate(3000, 20) == 20 &&
                       W::depthDamageRate(100000, 20) == 0 && W::depthDamageRate(395000, 20) == 2 &&
                       W::depthDamageRate(420000, 20) == 20 && W::depthDamageRate(460000, 20) == 200 &&
                       W::depthDamageRate(460000, 20, true) == 0;
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 300000, 0, 0);  // far above the water surface -> clamped
    world.update(0.02f);
    const bool clamped = std::abs(world.subPos().y - (world.seaLevel() + 29500)) < 1 && world.depth() == 500;
    const int hull0 = fe.player.ship.hullPercent();
    // FUN_00443170/FUN_00443280: a device crossing a 10000 damage step is highlighted until the next status redraw
    // (another change, a cargo change, the status mode)
    bool highlightOk = false;
    {
      fe.player.ship.takeDamage(300000, 1);
      world.update(0.02f);
      const int h1 = world.statusHighlights();
      for (int i = 0; i < 100; ++i) world.update(0.02f);  // 2 s later: still highlighted (no redraw)
      const int h2 = world.statusHighlights();
      const int freeBay = int(std::find(fe.player.cargo.begin(), fe.player.cargo.end(), -1) - fe.player.cargo.begin());
      if (freeBay < int(fe.player.cargo.size())) fe.player.cargo[size_t(freeBay)] = 30;  // cargo change -> redraw
      world.update(0.02f);
      const int h3 = world.statusHighlights();
      if (freeBay < int(fe.player.cargo.size())) fe.player.cargo[size_t(freeBay)] = -1;
      highlightOk = h1 > 0 && h2 == h1 && h3 == 0;
      std::printf("status highlight: after damage %d, 2 s later %d, after a cargo change %d\n", h1, h2, h3);
      fe.player.ship.repairAll();
      world.update(0.02f);
    }
    int hits = 0;  // damage steps (FUN_004bf650: 6 points each; no text in the original)
    auto totalDamage = [&] {
      long long sum = 0;
      for (const auto& [slot, d] : fe.player.ship.damageState()) sum += d;
      return sum;
    };
    long long dmgPrev = totalDamage();
    for (int i = 0; i < 300; ++i) {  // 6 s at the surface
      world.update(0.02f);
      const long long dmgNow = totalDamage();
      if (dmgNow > dmgPrev) ++hits;
      dmgPrev = dmgNow;
    }
    const int hull1 = fe.player.ship.hullPercent();
    world.setPose(300.5f, 300.5f, 1000, 0, 0);  // normal depth: no damage for an hour of rest
    world.update(0.02f);
    const int gapNormal = world.applySessionGapDamage(3600000);
    depthOk = CK(highlightOk) && CK(rates) && CK(clamped) && CK(hits >= 9) && CK(hits <= 11) && CK(hull1 > hull0) && CK(gapNormal == 0);
    std::printf("depth damage: rates %d, clamped at the surface %d, surface hits in 6 s %d, hull %d -> %d, rest damage %d\n",
                rates, clamped, hits, hull0, hull1, gapNormal);
  }
  // Alien artifacts (FUN_004116c0 / FUN_004074f0 / FUN_00407840 / FUN_00418cc0): 18 kinds, weapon bay; installed and
  // with energy they use 20 ms per tick; deep hull / afterburner / repair work unless a damper is active; past the
  // lifetime the artifact disappears
  if (section({"artifact"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    const Catalog& cat = fe.catalog();
    int kinds = 0;
    const CatalogItem *deep = nullptr, *burn = nullptr, *rep = nullptr, *damp = nullptr;
    for (const auto& it : cat.items)
      if (it.artifact != CatalogItem::Artifact::None) {
        kinds += it.installMask == 0x10;
        if (it.keyword == "DEEP_HULL_ARTIFACT") deep = &it;
        if (it.keyword == "AFTERBURNER_ARTIFACT") burn = &it;
        if (it.keyword == "REPAIR_ARTIFACT") rep = &it;
        if (it.keyword == "ANTI_ARTIFACT_ARTIFACT") damp = &it;
      }
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setPose(300.5f, 300.5f, 1000, 0, 0);
    Player& p = fe.player;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    bool ok = deep && burn && rep && damp && cargo::place(p, *deep, -1, 2) && cargo::place(p, *burn, -1, 2) && cargo::place(p, *rep, -1, 2);
    p.ship.setDamage(1, 50000);  // a damaged main engine for the repair artifact
    const int dmg0 = p.ship.device(1) ? p.ship.device(1)->damage : -1;
    for (int i = 0; i < 50; ++i) world.update(0.02f);  // 1 s
    const auto f1 = world.artifactFlags();
    const int db = int(std::find(p.cargo.begin(), p.cargo.end(), deep ? deep->id : -2) - p.cargo.begin());
    const int used = db < int(p.cargoFill.size()) ? p.cargoFill[size_t(db)] : -1;
    const int dmg1 = p.ship.device(1) ? p.ship.device(1)->damage : -1;
    const int expectRep = p.ship.device(1) ? p.ship.maxDamage(*p.ship.device(1)) * 1000 / 600000 : 0;
    const bool effects = f1.deepHull && f1.afterburner && f1.repair && used >= 980 && used <= 1020 &&
                         dmg0 - dmg1 >= expectRep - 50 && dmg0 - dmg1 <= expectRep + 50 &&
                         World::depthDamageRate(460000, 20, f1.deepHull) == 0;
    ok = ok && cargo::place(p, *damp, -1, 2);  // own damper: all effects suppressed
    for (int i = 0; i < 5; ++i) world.update(0.02f);
    const auto f2 = world.artifactFlags();
    const bool damped = !f2.deepHull && !f2.afterburner && !f2.repair;
    cargo::setFill(p, db, deep ? deep->artifactLifeMs - 10 : 0);  // nearly used up -> gone after the next tick
    for (int i = 0; i < 3; ++i) world.update(0.02f);
    const bool gone = std::count(p.cargo.begin(), p.cargo.end(), deep ? deep->id : -2) == 0;
    // FUN_00418d20: every installed artifact uses 3.0 power units per minute (+0xC0)
    LifeSupport::Input li;
    const ShipClass cls = world.shipClassData();
    const double e0 = LifeSupport::energyPerMinute(cls, li);
    li.artifacts = 2;
    const bool power = std::abs(LifeSupport::energyPerMinute(cls, li) - e0 - 6.0) < 1e-9;
    // ALIEN_DECODER in the cargo (FUN_00416cf0) switches font 1 from the alien font to plain text (FUN_004724d0)
    const bool noDec = !world.hasAlienDecoder();
    for (const auto& it : cat.items)
      if (it.keyword == "ALIEN_DECODER") cargo::place(p, it);
    const bool dec = world.hasAlienDecoder();
    // ANTI_ARTIFACT_WEAPON (FUN_00559f30): destroys the own installed artefacts (text 591), the SARAC sparks 3000 ms
    // (FUN_00535790): blexpl.bi every rand(20, 30) ms, 50 ms frames, size 100, lighten
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    bool anti = false;
    for (const auto& it : cat.items)
      if (it.keyword == "ANTI_ARTIFACT_WEAPON") anti = cargo::place(p, it, -1, 2);
    anti = anti && burn && rep && cargo::place(p, *burn, -1, 2) && cargo::place(p, *rep, -1, 2);
    int slot = 0;
    for (int k = 1; k <= 4 && !slot; ++k)
      if (const int b = weapons::weaponBay(p, k); b >= 0 && cargo::anchorOf(p, b) >= 0 &&
                                                  cat.find(p.cargo[size_t(cargo::anchorOf(p, b))]) &&
                                                  cat.find(p.cargo[size_t(cargo::anchorOf(p, b))])->keyword == "ANTI_ARTIFACT_WEAPON")
        slot = k;
    if (slot) weapons::select(p, cat, slot);
    int artsBefore = 0, artsAfter = 0;
    for (int c : p.cargo) if (const CatalogItem* it = cat.find(c); it && it->artifact != CatalogItem::Artifact::None) ++artsBefore;
    for (int i = 0; i < 110; ++i) world.update(0.02f);  // past the 2000 ms cool-down
    world.fireKey();
    const std::string antiMsg = world.popMessage();
    for (int c : p.cargo) if (const CatalogItem* it = cat.find(c); it && it->artifact != CatalogItem::Artifact::None) ++artsAfter;
    const int spark0 = world.debugSparkMs();
    for (int i = 0; i < 25; ++i) world.update(0.02f);
    int sparks = 0;
    for (const auto& e : world.debugEffects()) sparks += e.op == 1 && e.size == 100 && e.frameMs == 50;
    const bool antiOk = CK(anti) && CK(slot > 0) && CK(artsBefore >= 2) && CK(artsAfter == 0) &&
                        CK(antiMsg == cat.text(591)) && CK(spark0 == 3000) && CK(sparks >= 8);
    std::printf("anti-artefact weapon: slot %d, artefacts %d -> %d, sparks %d (msg '%s')\n", slot, artsBefore, artsAfter,
                sparks, antiMsg.c_str());
    artifactOk = CK(kinds == 18) && CK(ok) && CK(effects) && CK(damped) && CK(gone) && CK(power) && CK(noDec) && CK(dec) &&
                 CK(antiOk);
    std::printf("artifacts: kinds %d, effects %d (used %d ms, repaired %d of %d), damper suppresses %d, expired %d\n", kinds,
                effects, used, dmg0 - dmg1, expectRep, damped, gone);
  }
  // SONAR (FUN_00407890) + SIGHT (FUN_004078f0) artefacts: +0xC8 starts at 0 -> flags +0x400 / +0x404 at once; a shot
  // (+0x3FC) sets +0xC8 = 60000, counted down 20 per tick; both flags keep the police from attacking (FUN_0046f530)
  if (section({"cloak"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    Player& p = fe.player;
    TestWorld world(*vfs);
    world.setCargo(&p.cargo);
    world.setPlayer(&p);
    world.setShip(&p.ship);
    world.setPose(300.5f, 300.5f, 1000, 0, 0);
    bool placed = true;
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "SONAR_ARTIFACT" || it.keyword == "SIGHT_ARTIFACT") placed = placed && cargo::place(p, it, -1, 2);
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") placed = placed && cargo::place(p, it);
    for (int k = 0; k < 8; ++k) {  // make the launcher the active weapon (FUN_0045fcd0)
      const CatalogItem* aw = weapons::weaponAt(p, fe.catalog(), p.activeWeapon);
      if (aw && aw->launcher) break;
      weapons::selectNext(p, fe.catalog());
    }
    for (int i = 0; i < 101; ++i) world.update(0.02f);  // past the 2000 ms cool-down of FUN_0042aed0
    const bool at0 = world.debugCloaked();
    world.fireKey();
    world.update(0.02f);
    const bool afterShot = !world.debugCloaked();
    int ticks = 1;
    while (!world.debugCloaked() && ticks < 4000) {
      world.update(0.02f);
      ++ticks;
    }
    cloakOk = CK(placed) && CK(at0) && CK(afterShot) && CK(ticks >= 3000) && CK(ticks <= 3003);
    std::printf("cloak: placed %d, at start %d, off after the shot %d, back after %d ticks\n", placed, at0, afterShot, ticks);
  }
  // FUN_00520650 (vtable +0x44): face of the SARAC box crossed towards the projectile (1 front, 2 back, 3 top, 6 right)
  if (section({"face"})) {
    Submarine fsb;
    fsb.setBox(380, -380, 120, -200, 805, -700);
    fsb.pos = {0, 0, 0};
    fsb.setAngles(0, 0, 0);
    const int front = fsb.hitFace({0, 0, 3000}, {0, 0, -1}, 500), back = fsb.hitFace({0, 0, -3000}, {0, 0, 1}, 500);
    const int top = fsb.hitFace({0, 3000, 0}, {0, -1, 0}, 500), right = fsb.hitFace({3000, 0, 0}, {-1, 0, 0}, 500);
    const int inside = fsb.hitFace({0, 0, 0}, {0, 0, 1}, 0);
    faceOk = CK(front == 1) && CK(back == 2) && CK(top == 3) && CK(right == 6) && CK(inside == 0) && CK(fsb.insideBox({0, 0, 800})) &&
             CK(!fsb.insideBox({0, 0, 810}));
    // FUN_0054a240: with the docking device (+0x28C) an 11th point at pos + forward * DockingCoord.z hits objects
    ShipClass dc;
    dc.dockingReach = 1500 + 800;
    fsb.setClass(dc);
    CollisionEnv env;
    env.ground = [](float, float) { return -100000.0f; };
    env.solid = [](const Vec3& p) { return p.z > 1000 && p.z < 1600 && std::fabs(p.x) < 100 && std::fabs(p.y) < 100; };
    fsb.update(0.02f, env);
    const bool freeWithout = !fsb.blocked;
    fsb.dockDevice = true;
    fsb.update(0.02f, env);
    faceOk = CK(faceOk) && CK(freeWithout) && CK(fsb.blocked);
    std::printf("docking device point: without %d, with %d\n", freeWithout, fsb.blocked);
    std::printf("hit face: front %d back %d top %d right %d inside %d\n", front, back, top, right, inside);
  }
  // FUN_004b0b20: facets whose first three projected points wind clockwise on screen (y down) are not drawn (A198)
  if (section({"backface"})) {
    TestWorld world(*vfs);
    std::vector<uint16_t> fb(640 * 480);
    world.setView(World::View::External);
    int bestCull = 0, tOn = 0, tOff = 0, offCull = -1;
    const float poses[][2] = {{300, 300}, {200, 200}, {400, 250}, {250, 420}, {150, 330}, {350, 150}};
    for (const auto& p : poses) {
      world.setPose(p[0], p[1], 600, 30, -20);
      world.debugSetBackfaceCulling(true);
      world.draw(fb.data());
      int t1, p1, t2, p2;
      world.debugFacetCounts(t1, p1);
      const int c1 = world.debugCulledFacets();
      world.debugSetBackfaceCulling(false);
      world.draw(fb.data());
      world.debugFacetCounts(t2, p2);
      if (c1 > bestCull) {
        bestCull = c1;
        tOn = t1 + p1;
        tOff = t2 + p2;
        offCull = world.debugCulledFacets();
      }
    }
    std::printf("backface: %d facets culled, drawn %d with / %d without the test\n", bestCull, tOn, tOff);
    // A198: a facet with attached blocks and a point behind the camera - the side of its plane the camera
    // is on (the clipped winding of FUN_004b0b20); it must agree with the projected winding for points in front
    bool planeSide = false;
    {
      auto wind = [](const Vec3& a, const Vec3& b, const Vec3& c) {
        const float x0 = a.x / a.z, y0 = -a.y / a.z, x1 = b.x / b.z, y1 = -b.y / b.z, x2 = c.x / c.z, y2 = -c.y / c.z;
        return (y2 - y0) * (x1 - x0) - (y1 - y0) * (x2 - x0);
      };
      const Vec3 a{-100, -100, 500}, b{100, -100, 500}, c{0, 100, 600};
      const bool frontW = wind(a, b, c) >= 0, frontR = wind(a, c, b) >= 0;
      // the same plane cut by the near plane: one point behind the camera keeps the side
      const Vec3 d = a + (c - a) * -10.0f;  // on the plane, z = -500: det(d, b, c) = 11 det(a, b, c)
      planeSide = CK(d.z < 0) && CK(frontW != frontR) && CK(World::backFacingInCamera(a, b, c) == !frontW) &&
                  CK(World::backFacingInCamera(a, c, b) == !frontR) &&
                  CK(World::backFacingInCamera(d, b, c) == World::backFacingInCamera(a, b, c));
    }
    backfaceOk = CK(planeSide) && CK(bestCull > 0) && CK(offCull == 0) && CK(tOn < tOff);
  }
}
