// Self test: autopilot, teleporter, camera, lights, capsule, joystick, cheats, options
#include "selftest/common.h"

void runSeaFeatures() {
  // Autopilot (FUN_004c3f90 / FUN_004c5830 / FUN_004c0fb0): without a nav point text 277; target 400 m away at 60 deg ->
  // turns, travels and switches off with text 397 near the target; a manual key switches it off (167)
  if (section({"autopilot"})) {
    bool overObstacle = false;
    World w(*vfs);
    FrontEnd fa(*vfs);  // a SARAC with start tanks (without oxygen it would suffocate -> escape capsule)
    fa.newPlayer();
    fa.installStartTanks();
    Player& pl = fa.player;
    w.setCargo(&pl.cargo);
    w.setPlayer(&pl);
    w.setShip(&pl.ship);
    const Catalog cat = loadCatalog(*vfs);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    w.toggleAutopilot();
    const std::string noNav = w.popMessage();
    const Vec3 start = w.subPos();
    const float tx = start.x + 40000 * std::sin(1.047f), tz = start.z + 40000 * std::cos(1.047f);
    w.setNavPoint(tx, tz, 10);
    std::string arrived;
    float t = 0;
    for (; t < 400 && w.autopilotOn(); t += 0.02f) {
      w.update(0.02f);
      if (const std::string m = w.popMessage(); !m.empty()) arrived = m;
    }
    const Vec3 end = w.subPos();
    const float miss = std::hypot(end.x - tx, end.z - tz);
    const float aboveGround = (end.y - w.groundHeight(end.x, end.z)) / 100.0f;
    // FUN_004c3f20(2): the point is cleared (+0x308 = 0) -> on again without a point: 277; a new point turns it on
    const float wantY = w.groundHeight(tx, tz) + 1000;
    w.toggleAutopilot();
    const std::string cleared = w.popMessage();
    w.setNavPoint(tx + 20000, tz, 10);
    w.toggleAutopilot();  // off (167)
    w.popMessage();
    w.toggleAutopilot();  // the new point is kept: on again (278)
    const std::string again = w.popMessage();
    const int againMs = w.messageMs();
    w.subAction(SubAction::YawLeft, true);  // manual key -> off (167)
    w.subAction(SubAction::YawLeft, false);
    const std::string manual = w.popMessage();
    const int manualMs = w.messageMs();  // FUN_004c3ec0: 5000 ms
    // obstacles (FUN_0054b580 / FUN_004c2830): course straight across refinery 0 at 5 m above ground -> it climbs
    // over the building (top corners + 300 above the own lowest point) without touching it and arrives behind it
    {
      const Refinery& r0 = w.refineries().refineries[0];
      const float sx = float(r0.x), sz = float(r0.z) - 12000, ex = float(r0.x), ez = float(r0.z) + 12000;
      w.setPose(w.worldToCellX(sx), w.worldToCellZ(sz), 500, 0, 0);
      w.update(0.02f);
      w.setNavPoint(ex, ez, 10);
      bool touched = false;
      float maxY = -1e9f;
      float t2 = 0;
      for (; t2 < 400 && w.autopilotOn(); t2 += 0.02f) {
        w.update(0.02f);
        touched = touched || w.sub().blocked;
        maxY = std::max(maxY, w.subPos().y);
      }
      const Vec3 e2 = w.subPos();
      const auto mob = loadObject(*vfs, w.refineries().mainObject);
      const float topY = w.groundHeight(float(r0.x), float(r0.z)) + (mob ? float(mob->maxY - mob->minY) : 0.0f);
      overObstacle = mob && !touched && !w.autopilotOn() && std::hypot(e2.x - ex, e2.z - ez) < 2500 && maxY > topY;
      std::printf("autopilot over refinery 0 (top %.0f m above its ground): touched %d, highest %.0f m, end miss %.0f cm, "
                  "%.0f s, on %d\n",
                  (topY - w.groundHeight(float(r0.x), float(r0.z))) / 100.0f, touched,
                  (maxY - w.groundHeight(float(r0.x), float(r0.z))) / 100.0f, std::hypot(e2.x - ex, e2.z - ez), t2,
                  w.autopilotOn());
    }
    // FUN_004788b0: leaving a refinery without owner -> 249 / 255 for 7000 ms
    std::string refLeave, refSold;
    int refLeaveMs = 0, refSoldMs = 0;
    float refBack = -1;  // FUN_004788b0: 1/10 of the forward row back (~102 cm), docking device retracted
    bool refDevice = true;
    float refSpeed = 0;
    {
      int free = -1;
      for (int k = 0; k < int(w.refineries().refineries.size()) && free < 0; ++k)
        if (w.refineries().refineries[size_t(k)].state == 0) free = k;
      if (free >= 0) {
        w.setDockingDevice(true);
        const Vec3 p0 = w.subPos();
        w.debugSub().speed = 123;  // FUN_004788b0 keeps +0x154
        w.undockRefinery(free);
        refSpeed = w.sub().speed;
        const Vec3 d = w.subPos() - p0;
        refBack = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        refDevice = w.dockingDevice();
        refLeave = w.popMessage();
        refLeaveMs = w.messageMs();
        w.sellRefineryToCity(free, 1);
        refSold = w.popMessage();
        refSoldMs = w.messageMs();
      }
    }
    // FUN_00518d50: sale question at sea when the effective level rises from 3 to 4 (kind 4, 10 s, Y / N / timeout)
    bool askOk = false;
    {
      auto& refs = w.refineries().refineries;
      int k = -1, home = 0;
      for (int i = 0; i < int(refs.size()) && k < 0; ++i)
        if (refs[size_t(i)].state == 0 && refs[size_t(i)].ownerMask) k = i;
      if (k >= 0) {
        Refinery& r = refs[size_t(k)];
        home = 1;
        while (!((r.ownerMask >> (home - 1)) & 1)) ++home;
        w.setHomeCity("", home);
        r.state = 1;
        const long long now = w.wallS();
        int lv = 0;
        for (auto& pl : r.places)
          if (!pl.torpedo) {
            pl.level = ++lv <= 5 ? lv : 0;
            pl.placedS = lv <= 3 ? now - 100000 : lv == 4 ? now - 5400 + 2 : now;  // level 4 ready in 2 s
          }
        w.noteRefineryLevel(k);
        w.popMessage();
        w.debugAdvanceWall(1);
        w.update(0.02f);
        const bool early = w.sellQuestionOpen();  // still level 3
        w.debugAdvanceWall(2);
        w.update(0.02f);
        const std::string q = w.popMessage();
        const int qMs = w.messageMs();
        const bool open = w.sellQuestionOpen();
        const int sold = w.answerSellQuestion(true);
        const std::string done = w.popMessage();
        const int doneMs = w.messageMs();
        // again with "N" and with the 10-s timeout
        for (auto& pl : r.places) if (!pl.torpedo && pl.level == 4) pl.placedS = w.wallS() - 5400 + 1;
        w.noteRefineryLevel(k);
        w.debugAdvanceWall(2);
        w.update(0.02f);
        w.popMessage();
        const bool open2 = w.sellQuestionOpen();
        const int no = w.answerSellQuestion(false);
        for (auto& pl : r.places) if (!pl.torpedo && pl.level == 4) pl.placedS = w.wallS() - 5400 + 1;
        w.noteRefineryLevel(k);
        w.debugAdvanceWall(2);
        w.update(0.02f);
        w.popMessage();
        const bool open3 = w.sellQuestionOpen();
        for (int i = 0; i < 520; ++i) w.update(0.02f);
        const bool expired = !w.sellQuestionOpen();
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
    autopilotOk = CK(refMsgs) && CK(noNav == cat.text(277)) && CK(!w.autopilotOn()) && CK(arrived.find(cat.text(397)) != std::string::npos) &&
                  CK(miss < 2500) && CK(again == cat.text(278)) && CK(manual == cat.text(167)) &&
                  CK(againMs == 3000) && CK(manualMs == 5000) &&
                  CK(cleared == cat.text(277)) && CK(std::fabs(end.y - wantY) <= 100) && CK(overObstacle);
    std::printf("autopilot: '%s', arrived after %.0f s, miss %.0f cm, %.1f m above ground (target height off by %.0f cm), "
                "'%s', '%s'\n", noNav.c_str(), t, miss, aboveGround, end.y - wantY, again.c_str(), manual.c_str());
  }
  // AUTOPILO.DLG (FUN_004d97d0): map click FUN_004a0d70, lines 29..33 (FUN_004d8940 / FUN_004d8e80), camera list
  // view FUN_004daf70 (button 8), "Ok" checks (height 4..max, depth question 0x21, city question 0x25, unchanged
  // point, silent running)
  if (section({"autopilotScreen"})) {
    World w(*vfs);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    FrontEnd fe(*vfs);
    const Catalog& cat = fe.catalog();
    auto base = [&] {
      FrontEnd::NavInfo n;
      n.playerX = w.subPos().x; n.playerY = w.subPos().y; n.playerZ = w.subPos().z;
      n.sea = w.seaLevel();
      n.ground = [&](float x, float z) { return w.groundHeight(x, z); };
      n.vFull = int(w.sub().throttleSpeed(100));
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
    World w(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    w.setCargo(&pl.cargo);
    w.setPlayer(&pl);
    w.setShip(&pl.ship);
    const auto& pads = w.teleportPads();
    int first = -2, second = -2;
    if (!pads.empty()) {
      const Vec3 p = pads[0];
      w.setPose(w.worldToCellX(p.x), w.worldToCellZ(p.z), p.y - w.groundHeight(p.x, p.z), 0, 0);
      first = w.teleportPadEntered();
      second = w.teleportPadEntered();
    }
    FrontEnd fe(*vfs);
    fe.player.credits = 1000;
    FrontEnd::NavInfo n;
    n.teleport = true;
    n.playerX = w.subPos().x;
    n.playerZ = w.subPos().z;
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
    if (conf) w.teleportTo(fe.nav.navX, fe.nav.navZ, fe.nav.height);
    const Vec3 end = w.subPos();
    const bool moved = conf && std::abs(end.x - fe.nav.navX) < 1 && std::abs(end.y - (w.groundHeight(end.x, end.z) + fe.nav.height * 100.0f)) < 1;
    // with sea level (terrain +0x5C = 524288) and ground: height 999 m > maximum -> corrected to the maximum
    FrontEnd::NavInfo n2 = n;
    n2.sea = w.seaLevel();
    n2.playerY = w.subPos().y;
    n2.ground = [&](float x, float z) { return w.groundHeight(x, z); };
    fe.openNavigation(n2);
    fe.click(mx, my + 15);
    fe.click(505, 103);  // height field 26
    fe.key(8); fe.key(8);
    fe.text("999");
    fe.click(567 + 5, 282 + 5);
    const float gt = w.groundHeight(fe.nav.navX, fe.nav.navZ);
    const int maxH = int(((w.seaLevel() - gt) + 0x733c) / 100);
    // 1174 m of water here: 999 m is below the maximum and the depth rule (5000..390000) holds -> allowed
    const float d999 = w.seaLevel() + (300 - 999) * 100.0f - gt;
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
    teleportOk = CK(pads.size() == 32) && CK(first == 0) && CK(second == -1) && CK(conf) && CK(moved) && CK(expect > 0) && CK(capped) && CK(linesOk) &&
                 CK(w.seaLevel() == 524288.0f) && CK(badInput) && CK(lowMsg) && CK(closed) && CK(freeJump);
    std::printf("teleport rules: sea %.0f, ground %.0f, max height %d m, rules ok %d\n", w.seaLevel(), gt, maxH, capped);
    std::printf("teleport: pads %zu, entered %d/%d, cost %d, credits %d, confirmed %d, moved %d, lines %d ('%s')\n",
                pads.size(), first, second, expect, fe.player.credits, fe.teleportConfirmed, moved, linesOk,
                fe.debugText(35).c_str());
  }
  // Cameras (FUN_004d60b0): C -> PHOTO.DLG with the name field; Return adds a camera 5 m above the SARAC; same name
  // refused; "Betrachte" views from it; savegame round trip; the photo list in the map screen sets the nav point
  if (section({"camera"})) {
    FrontEnd fe(*vfs);
    World w(*vfs);
    fe.player.ship.load(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    FrontEnd::NavInfo n;
    n.camera = true;
    n.newCamera = true;
    fe.openNavigation(n);
    const bool focus = fe.wantsTextInput();
    fe.text("Riff");
    fe.key(13);
    bool added = false;
    if (fe.cameraAddRequested) { fe.cameraAddRequested = false; added = w.addCamera(fe.cameraAddName); fe.setCameras(fe.player.cameras); }
    const bool dup = !w.addCamera("Riff");
    w.addCamera("Zweite");
    const Player::Camera c0 = fe.player.cameras.empty() ? Player::Camera{} : fe.player.cameras[0];
    const bool above = std::abs(c0.y - (w.subPos().y + 500)) < 1;
    w.viewCamera(0);
    bool viewing = w.view() == World::View::Photo;
    {  // controls (FUN_004b44b0 / FUN_004b4550): 50 right-arrow events 20 ms apart -> 49 steps of forward += side * 20
      // >> 10, renormalised (~0.957 rad); 10 up events -> 9 steps (~0.18 rad); 5 resets; stored camera unchanged
      auto yawOf = [&] { return std::atan2(double(w.photoFwd()[0]), double(w.photoFwd()[2])); };
      const double y0 = yawOf();
      for (int i = 0; i < 50; ++i) { w.photoKey(World::PhotoRight); w.update(0.02f); }
      double turned = yawOf() - y0;
      if (turned < -3.14159) turned += 6.28318;
      w.photoKeyOther();
      for (int i = 0; i < 10; ++i) { w.photoKey(World::PhotoUp); w.update(0.02f); }
      const double tilted = std::asin(w.photoFwd()[1] / 1024.0);
      w.resetPhotoView();
      const bool reset = w.photoFwd()[0] == fe.player.cameras[0].f[0] && w.photoFwd()[2] == fe.player.cameras[0].f[2];
      const int* F = w.photoFwd();
      const int* U = w.photoUp();
      const int dotFU = F[0] * U[0] + F[1] * U[1] + F[2] * U[2];  // rows stay orthogonal (FUN_00553370 renormalises)
      // integer steps (>> 10, shiftDiv towards zero) give a bit less than 49 * atan(20 / 1024)
      viewing = viewing && turned > 0.85 && turned < 0.96 && tilted > 0.13 && tilted < 0.18 && reset &&
                std::abs(dotFU) < 1024 * 8 &&
                std::abs(fe.player.cameras[0].yaw - c0.yaw) < 1e-6f;
      std::printf("camera view controls: turned %.3f rad by 50 events, tilted %.3f, reset %d\n", turned, tilted, reset);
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
    m.ground = [&](float x, float z) { return w.groundHeight(x, z); };
    fe.openNavigation(m);
    fe.setCameras(fe.player.cameras);
    const bool listHidden = fe.debugHidden(35) && !fe.debugHidden(26);  // FUN_004daf70(0): input view first
    fe.click(456 + 5, 282 + 5);  // 8 "Kameraliste An/Aus" -> list view (FUN_004daf70(1))
    const bool listShown = !fe.debugHidden(35) && fe.debugHidden(26) && !fe.debugHidden(29);
    // click into list 35 (466, 215): first line height ~ font 11 -> second line at +14
    for (int y = 216; y < 250 && fe.selectedCamera != 1; ++y) fe.click(470, y);
    // FUN_004d97d0 event 0x26: height = (camera y - ground) / 100, shown in line 29; the hidden input keeps "20"
    const int wantH = int((fe.player.cameras[1].y - w.groundHeight(fe.player.cameras[1].x, fe.player.cameras[1].z)) / 100.0f);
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
      w.drawNavMap(nfb.data(), 0, 15, 0, 1, false, 0, 0);
      const uint16_t yellow = 0xFFE0, red = 0xF800;
      const bool cross = nfb[size_t(15 + cy) * 640 + cx + 2] == yellow && nfb[size_t(15 + cy + 2) * 640 + cx + 1] == red;
      if (!cross) std::printf("nav map pixels at %d,%d: %04X %04X\n", cx, cy, nfb[size_t(15 + cy) * 640 + cx + 2], nfb[size_t(15 + cy + 2) * 640 + cx + 1]);
      std::fill(nfb.begin(), nfb.end(), 0);
      const float tx = cm.x + 200000, tz = cm.z;
      int nx, ny;
      at(tx, tz, nx, ny);
      w.drawNavMap(nfb.data(), 0, 15, 1, -1, true, tx, tz);
      const uint16_t navC = uint16_t(((0x50 & 0xf8) << 8) | ((0xff & 0xfc) << 3) | (0xb4 >> 3));
      fe.player.cameras[1].x -= 100000;
      navMap = cross && nfb[size_t(15 + ny + 2) * 640 + nx - 2] == navC;
      std::printf("navigation map: camera cross %d, nav square %d\n", cross, nfb[size_t(15 + ny + 2) * 640 + nx - 2] == navC);
    }
    w.deleteCamera(0);
    cameraOk = CK(navMap) && CK(focus) && CK(added) && CK(dup) && CK(above) && CK(viewing) && CK(saved) && CK(nav) && CK(fe.player.cameras.size() == 1) &&
               CK(w.view() == World::View::Cockpit);
    std::printf("cameras: focus %d, added %d, dup refused %d, above %d, view %d, saved %d, list->nav %d, left %zu\n", focus,
                added, dup, above, viewing, saved, nav, fe.player.cameras.size());
  }
  // Lights (FUN_004beb10 / FUN_0043b4c0): L cycles 1 -> 2 -> 3 -> 1; cockpit darkness 0 / 64 / 192; energy per
  // minute: base 0.1 + light 0.1 (mode 1) / 0.05 (mode 2) / 0 (mode 3)
  if (section({"light"})) {
    World w(*vfs);
    ShipSystems ship;
    ship.load(*vfs);
    w.setShip(&ship);
    // "Lichteffekte" (FUN_00457990 0x457c4d): with main lamps the cockpit darkness is 0x70 - 64 main - 32 side avg -
    // 16 marker (per 100) plus the LMASK0 mask; without the option 0xE0 - 128 - 64 - 32
    World::Graphics noLights;
    noLights.lights = false;
    const int d1 = w.viewDarkness();
    const bool mask1 = w.headlightMask();
    w.cycleLights();
    const int m2 = w.lightMode(), d2 = w.viewDarkness();
    w.setGraphics(noLights);
    const int d2off = w.viewDarkness();
    const bool maskOff = w.headlightMask();
    w.setGraphics({});
    w.cycleLights();
    const int m3 = w.lightMode(), d3 = w.viewDarkness();
    const bool mask3 = w.headlightMask();
    w.cycleLights();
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
    const ShipClass cls = w.shipClassData();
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
        const Camera& c = w.camera();
        return Vec3{std::sin(c.yaw) * std::cos(c.pitch), std::sin(c.pitch), std::cos(c.yaw) * std::cos(c.pitch)};
      };
      auto row = [](const int* r, float s) { return Vec3{r[0] * s / 1024, r[1] * s / 1024, r[2] * s / 1024}; };
      const Submarine& sb = w.sub();
      struct L { World::View v; const int* r; float s; int ahead; int dark; int mask; };
      // lights mode 1, full efficiency: main = side = marker = 100
      const L ls[] = {{World::View::Cockpit, sb.fwdRow(), 1, 200, 0, 0},
                      {World::View::Port, sb.sideRow(), -1, 0, 0x70 - 64 - 16 - 32, 1},
                      {World::View::Starboard, sb.sideRow(), 1, 0, 0x70 - 64 - 16 - 32, 1},
                      {World::View::Aft, sb.fwdRow(), -1, 200, 0xE0 - 32 - 16 - 32, -1},
                      {World::View::Up, sb.upRow(), 1, 0, 0xE0 - 32 - 8 - 48, -1},
                      {World::View::Down, sb.upRow(), -1, 0, 0xE0 - 32 - 32 - 48, -1}};
      for (const L& l : ls) {
        w.setView(l.v);
        const Vec3 f = camFwd(), e = row(l.r, l.s);
        const Vec3 eye = sb.pos + row(sb.fwdRow(), float(l.ahead)) + row(sb.upRow(), 100);
        const Vec3 d = w.camera().pos - eye;
        const bool ok = std::fabs(f.x - e.x) < 0.02f && std::fabs(f.y - e.y) < 0.02f && std::fabs(f.z - e.z) < 0.02f &&
                        std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) < 1.0f && w.viewDarkness() == l.dark &&
                        w.headlightMaskImage() == l.mask;
        if (!ok)
          std::printf("look %d: fwd %.2f %.2f %.2f vs %.2f %.2f %.2f, eye off %.1f, dark %d vs %d, mask %d\n", int(l.v), f.x, f.y,
                      f.z, e.x, e.y, e.z, std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z), w.viewDarkness(), l.dark,
                      w.headlightMaskImage());
        looks = looks && ok;
      }
      w.setView(World::View::Cockpit);
    }
    // resolution 2 / 3 (FUN_00530370 / FUN_00530470): rows doubled / 2x2 blocks; the kept low-res pixel samples the
    // full position 2 Y + 1 (half-pixel shifted render): row 0 of res 2 differs from row 0 of res 1 somewhere
    bool lowRes = false;
    {
      w.setView(World::View::Forward);
      std::vector<uint16_t> f1(640 * 480), f2(640 * 480), f3(640 * 480);
      World::Graphics g;
      g.visualEffects = false;  // no particles (FUN_005365c0 draws after the enlargement)
      w.setGraphics(g);
      w.draw(f1.data());
      g.resolution = 2;
      w.setGraphics(g);
      w.draw(f2.data());
      g.resolution = 3;
      w.setGraphics(g);
      w.draw(f3.data());
      w.setGraphics({});
      w.setView(World::View::Cockpit);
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
      w.setGraphics(gs);
      w.setView(World::View::Forward);
      w.draw(fs.data());
      w.setView(World::View::Cockpit);
      w.setGraphics({});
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
      World w2(*vfs);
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
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e1, 1000, 100, true);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e2, 1000, 100, true);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e3, 1000, 100, true);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e4, 1000, 100, true);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e5, 1000, 2100, true);  // area reaches cell (kx + 1, kz + 2)
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e6, 1000, 100, true);
      w2.spawnEffect("OBJECT\\EXPL\\EXPL.BI", e7, 1000, 100, true);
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
    lightOk = CK(cellOrder) && CK(lightOrder) && CK(lowRes) && CK(looks) && CK(d1 == 0) && CK(mask1) && CK(m2 == 2) && CK(d2 == 0x70 - 64 - 16) && CK(d2off == 64) && CK(!maskOff) &&
              CK(m3 == 3) && CK(d3 == 192) && CK(!mask3) && CK(maskRast) && CK(w.lightMode() == 1) && CK(e1 > e3) && CK(lit >= 29) &&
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
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setHomeCity("Gabriel", 2);
    // start mission on the Passage news (text 259 with item 40), Gabriel's news (memory 3) empty without wars
    const auto passNews = w.cityNewsFor(1).lines;
    const CatalogItem* mi = fe.catalog().find(40);
    const bool startMission = mi && passNews.size() == 1 && passNews[0].find("25000") != std::string::npos &&
                              passNews[0].find(mi->name) != std::string::npos && w.radio().slotChannel(3) == 991 &&
                              w.radio().messagesOf(991).empty();
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    for (int i = 0; i < 200 && !w.destroyed(); ++i) fe.player.ship.takeDamage(1000, 0);
    std::string msg;
    int capsuleTicks = 0;
    for (int t = 0; t < 1200 && !w.capsuleReady(); ++t, ++capsuleTicks) {
      w.update(0.02f);
      if (const std::string m = w.popMessage(); m.find(fe.catalog().text(201)) != std::string::npos) msg = m;
    }
    const bool ready = w.capsuleReady() && capsuleTicks >= 990 && capsuleTicks <= 1001;  // 20000 ms (FUN_004bb610)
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
    if (newShip) w.recoverFromCapsule();
    // Alt+P (FUN_00460280): an intact SARAC is destroyed on purpose -> capsule; a second press does nothing
    const bool released = w.releaseCapsule() && w.destroyed();
    w.update(0.02f);
    const bool releasedCapsule = w.inCapsule() && !w.releaseCapsule();
    w.recoverFromCapsule();
    // A225: demo revival FUN_00532b90 - homeless: ban bit of +0x3CE cleared, credits -10000, joined again,
    // start equipment; the SARAC comes back alive in front of a gate of the first world city (FUN_004c0ad0)
    bool demoRevive = false;
    {
      w.releaseCapsule();
      w.update(0.02f);
      const bool caps = w.inCapsule();
      fe.mode = GameMode::Demo;
      fe.homeCity = 0;
      fe.player.lastHome = 3;
      fe.player.banned = 0x4 | 0x1;
      fe.player.credits = 50000;
      fe.cityJoins.clear();
      fe.reviveDemo();
      w.reviveDemo();
      float best = 1e9f;
      for (const auto& [inst, g] : w.cityGates(0)) {
        const Vec3 d = w.gateExitPoint(inst, g) - w.subPos();
        best = std::min(best, std::sqrt(d.x * d.x + d.z * d.z));
      }
      demoRevive = CK(caps) && CK(!w.inCapsule()) && CK(!w.destroyed()) && CK(fe.homeCity == 3) &&
                   CK(fe.player.banned == 0x1) && CK(fe.player.credits == 40000) && CK(fe.cityJoins.size() == 1) &&
                   CK(!w.cityGates(0).empty()) && CK(best < 3000.0f) && CK(cargo::itemCount(fe.player) > 0);
      std::printf("demo revival: home %d, credits %ld, gate distance %.0f\n", fe.homeCity, long(fe.player.credits), best);
      fe.mode = GameMode::Full;
    }
    capsuleOk = CK(demoRevive) && CK(startMission) && CK(msg.find("Gabriel") != std::string::npos) && CK(ready) && CK(inYard) && CK(stays) && CK(newShip) && CK(released) &&
                CK(releasedCapsule) && CK(!w.destroyed()) && CK(!w.inCapsule());
    std::printf("capsule release key: destroyed %d, capsule %d\n", released, releasedCapsule);
    std::printf("capsule: '%s', ready %d, yard %d, stays %d, bought same type %d, alive %d\n", msg.c_str(), ready, inYard,
                stays, newShip, !w.destroyed());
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
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 45, 0);
    w.update(0.02f);
    FrontEnd::NavInfo n;
    n.dormant = true;
    n.tooDeep = w.tooDeepForDormant();
    fe.openNavigation(n);
    fe.click(567 + 5, 282 + 5);  // Ok (6)
    const bool conf = fe.dormantConfirmed;
    if (conf) w.startDormant();
    // FUN_004b66a0: state 1 sinks (half range) until ground contact, then the 10 s countdown (state 2)
    std::string msg;
    float t = 0, tGround = -1;
    const float y0 = w.subPos().y;
    float yGround = y0;
    bool countdownSilent = true;
    for (; t < 60 && !w.dormantDone(); t += 0.02f) {
      w.update(0.02f);
      if (tGround < 0 && w.dormantCounting()) { tGround = t; yGround = w.subPos().y; }
      if (const std::string m = w.popMessage(); !m.empty()) {
        if (msg.empty()) msg = m;
        countdownSilent = countdownSilent && w.messageSilent();  // FUN_0043a880(..., 1, 1): no WARNING
      }
    }
    const bool sank = tGround >= 0 && yGround < y0 - 100 &&
                      std::abs(yGround - w.groundHeight(w.subPos().x, w.subPos().z)) < 2000;
    std::printf("dormant sink: %.1f s, y %.0f -> %.0f (ground %.0f)\n", tGround, y0, yGround,
                w.groundHeight(w.subPos().x, w.subPos().z));
    const Vec3 p = w.subPos();
    fe.endSessionDormant(p.x, p.y, p.z, w.subYaw(), w.tooDeepForDormant());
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
  if (section({"silent"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    w.subAction(SubAction::ThrottleUp, true);
    for (int i = 0; i < 50; ++i) w.update(0.02f);
    w.subAction(SubAction::ThrottleUp, false);
    const bool driving = w.sub().engines && w.sub().throttlePercent() > 0;
    w.popMessage();
    w.silentKey();
    const bool on = w.silentRunning() && !w.messageSilent() && !w.sub().engines && w.sub().throttlePercent() == 0 && w.lightMode() == 4 &&
                    w.popMessage() == fe.catalog().text(126);
    w.subAction(SubAction::ThrottleUp, true);
    for (int i = 0; i < 10; ++i) w.update(0.02f);
    w.subAction(SubAction::ThrottleUp, false);
    const bool refused = w.sub().throttlePercent() == 0 &&
                         w.popMessage() == fe.catalog().text(118) + "\n" + fe.catalog().text(125);
    w.engineKey();  // ends silent running, engines on afterwards
    const bool ending = w.silentEndMs() == 5000 && w.popMessage() == fe.catalog().text(127);
    for (int i = 0; i < 240; ++i) w.update(0.02f);
    const bool still = w.silentRunning() && !w.sub().engines;
    for (int i = 0; i < 15; ++i) w.update(0.02f);
    const bool off = !w.silentRunning() && w.lightMode() == 1 && w.sub().engines;
    w.startDormant();
    w.update(0.02f);
    w.engineKey();
    const bool wake = !w.dormantRunning() && w.silentRunning() && w.silentEndMs() == 5000;
    // Strg Alt F3 (FUN_004608d0, DAT_005dc5c8): without quartering the height of a non-planar cell changes somewhere
    bool quarterDiff = false;
    for (float dx = 0; dx < 20000 && !quarterDiff; dx += 137) {
      const float x = 30000 + dx, z = 30000 + dx * 0.7f;
      const float h1 = w.groundHeight(x, z);
      Terrain::quartering = false;
      const float h0 = w.groundHeight(x, z);
      Terrain::quartering = true;
      quarterDiff = std::abs(h1 - h0) > 1;
    }
    // Strg Alt F2 (FUN_00460920): the movers' light cones off and on again
    w.toggleMoverCones();
    const bool cones = !w.moverCones();
    w.toggleMoverCones();
    silentOk = CK(driving) && CK(on) && CK(refused) && CK(ending) && CK(still) && CK(off) && CK(wake) && CK(quarterDiff) &&
               CK(cones) && CK(w.moverCones());
    std::printf("silent: on %d refused %d ending %d still %d off %d dormant->silent %d\n", on, refused, ending, still, off, wake);
  }
  // Energy failure (FUN_004b66a0 0x4b7205..): message 200 once, engines off, sinking with half range until the lowest
  // test point is within 300 of the ground (vtable +0x3C >= -300)
  if (section({"noEnergy"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    for (int sl = 0; sl < int(fe.player.ship.slots().size()); ++sl) fe.player.ship.removeTank(sl);
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    const float g = w.groundHeight(w.subPos().x, w.subPos().z);
    w.debugEmptyEnergyReserve();
    std::string msg;
    const float y0 = w.subPos().y;
    float y1 = y0;  // after 10 s: later a passing animal may push the resting SARAC (FUN_004b66a0 object push)
    for (int i = 0; i < 1000; ++i) {
      w.update(0.02f);
      if (const std::string m = w.popMessage(); !m.empty() && msg.empty()) msg = m;
      if (i == 499) y1 = w.subPos().y;
    }
    const int gap = w.sub().groundGap(CollisionEnv{[&](float x, float z) { return w.groundHeight(x, z); }, {}, {}});
    noEnergyOk = CK(msg == fe.catalog().text(200)) && CK(y1 < y0 - 100) && CK(gap >= -301) && CK(!w.sub().engines);
    std::printf("no energy gap %d\n", gap);
    std::printf("no energy: '%s', y %.0f -> %.0f (ground %.0f), engines %d\n", msg.c_str(), y0, y1, g, int(w.sub().engines));
  }
  // Options (FUN_004d0b10 / FUN_004ccd80): main menu 3 -> OPTIONS.DLG, 2 -> MUS_SOU.DLG; bar button 25 = sound level 8,
  // check box 34 switches the music off; Ok stores sarac.cfh (0x9B bytes like FUN_004274b0), Abbrechen restores
  // Floating particles (FUN_00532e50 / FUN_005365c0 / FUN_00536050): 2222 groups around the camera, drawn after the
  // scene in RGB(50,150,250) shades (only with "Visuelle Effekte"); a view change scatters them anew
  if (section({"particles"})) {
    World w(*vfs);
    w.setView(World::View::Forward);
    std::vector<uint16_t> fb(640 * 480);
    w.draw(fb.data());
    w.draw(fb.data());
    const size_t n = w.particleCount();
    const int drawn = w.particlesDrawn();
    // a camera jump alone does not scatter them (DAT_00643c84 only from the view, teleport, return to the sea): far
    // away they wrap back by 2 * 0x1000 per frame and axis (FUN_00536050) - nothing drawn; the teleport scatters them
    const Vec3 home = w.subPos();
    w.teleportSub(home + Vec3{300000, 0, 0});
    w.draw(fb.data());
    const int drawnJump = w.particlesDrawn();
    w.teleportTo(home.x + 300000, home.z, 40);
    w.draw(fb.data());
    w.draw(fb.data());
    const int drawnTele = w.particlesDrawn();
    w.teleportSub(home);
    w.setView(World::View::Forward);
    w.draw(fb.data());
    w.draw(fb.data());
    std::printf("particles after a jump %d, after the teleport %d\n", drawnJump, drawnTele);
    // blue dominates green in the particle colour (b 31 of 31, g 37 of 63 unfogged) - count such pixels
    int bluish = 0;
    for (uint16_t c : fb) bluish += (c & 31) > 20 && ((c >> 11) & 31) < (c & 31) / 2;
    // ground bubbles (FUN_00535b20): up to 4, start (0) -> loop (1) once the 8 x 120 ms flick ran -> end (2)
    size_t maxBubbles = 0;
    bool kind1 = false, kind2 = false, grounded = true;
    w.setPose(300, 300, 400, 40, 0);  // 4 m above the ground (bubbles farther than 5000 cm in 3D are removed)
    for (int t = 0; t < 1500; ++t) {  // 30 s, turning slowly so that bubbles come into view
      w.update(0.02f);
      w.draw(fb.data());
      maxBubbles = std::max(maxBubbles, w.bubbleCount());
      for (size_t i = 0; i < w.bubbleCount(); ++i) {
        if (w.bubbleKind(i) == 0) {  // vtable +0x28 = FUN_004b04e0: lowest point on the ground (not ground + 200)
          const Vec3 bp = w.bubblePos(i);
          grounded = grounded && std::fabs(bp.y + w.bubbleMinY(i) - w.groundHeight(bp.x, bp.z)) < 1.0f;
        }
        kind1 = kind1 || w.bubbleKind(i) == 1;
        kind2 = kind2 || w.bubbleKind(i) == 2;
      }
    }
    World::Graphics off;
    off.visualEffects = false;
    w.setGraphics(off);
    w.draw(fb.data());
    const int drawnOff = w.particlesDrawn();
    const size_t nOff = w.particleCount();
    // A166: a successor starts with its predecessor's drawn distance (+0x24 is uninitialised in the original); with
    // the camera of the last draw that is its own distance within one frame of movement (the first ones still carry
    // the distance drawn before the jump of setPose, like +0x24 of any drawn object after a teleport)
    int inherited = 0, near = 0;
    for (const auto& bs : w.bubbleStarts()) {
      inherited += bs.start == bs.pred;
      near += std::fabs(bs.start - bs.actual) < 50.0f;
    }
    const int starts = int(w.bubbleStarts().size());
    std::printf("bubbles: max %zu, loop %d, end %d, off %zu, inherited %d/%d, near %d\n", maxBubbles, kind1, kind2,
                w.bubbleCount(), inherited, starts, near);
    const bool bubblesOk = CK(starts > 0) && CK(inherited == starts) && CK(near >= starts - 2) && CK(grounded) && CK(maxBubbles >= 1) && CK(maxBubbles <= 4) && CK(kind1) && CK(kind2) && CK(w.bubbleCount() == 0);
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
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    const float yaw0 = w.sub().yaw;
    joy::Raw raw;
    raw.ok = true;
    raw.x = 0;
    raw.y = c.yC;
    raw.z = 30000;
    raw.r = c.rC;
    const World::JoyOptions on{true, true, true};
    w.joystickFrame(raw, c, on, false);  // the first throttle call only stores the position
    const bool firstNone = w.joyTick().throttle == Submarine::kNoThrottle && w.joyTick().x == -768;
    for (int i = 0; i < 25; ++i) { w.joystickFrame(raw, c, on, false); w.update(0.02f); }
    const float yaw1 = w.sub().yaw;
    raw.x = c.xC;
    raw.z = 22937;
    w.joystickFrame(raw, c, on, false);
    w.update(0.02f);
    const int thr = w.sub().throttlePercent();
    const bool engines = w.sub().engines;
    // POV: 90 -> starboard view, centred -> the view before the first press
    raw.pov = 90;
    w.joystickFrame(raw, c, on, false);
    const bool starboard = w.view() == World::View::Starboard;
    raw.pov = -1;
    w.joystickFrame(raw, c, on, false);
    const bool restored = w.view() == World::View::Cockpit;
    // autopilot on + stick moved -> FUN_004c3ec0(1)
    w.setNavPoint(w.subPos().x + 40000, w.subPos().z, 10);
    const bool apOn = w.autopilotOn();
    w.popMessage();
    raw.x = 65535;
    w.joystickFrame(raw, c, on, false);
    w.update(0.02f);
    const bool apOff = apOn && !w.autopilotOn() && w.popMessage() == loadCatalog(*vfs).text(167);
    std::printf("joystick: yaw %.4f -> %.4f, throttle %d\n", yaw0, yaw1, thr);
    const bool sub = CK(firstNone) && CK(std::remainder(yaw1 - yaw0, 6.2831853f) < -0.01f) && CK(thr == 50) && CK(engines) && CK(starboard) &&
                     CK(restored) && CK(apOff);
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
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.setView(World::View::External);
    w.update(0.02f);
    w.toggleWinch();
    const bool outside = CK(!w.winchOn());
    w.setView(World::View::Cockpit);
    w.toggleWinch();
    const bool on = CK(w.winchOn()) && CK(w.helpTopic() == "TOWING");
    std::vector<uint16_t> fb(640 * 480, 0);
    w.setMouse(320, 240);
    w.draw(fb.data());
    int ax = 0, ay = 0;
    w.winchAim(ax, ay);
    int green = 0;
    for (uint16_t v : fb) green += v == 0x0640;
    const bool display = CK(ax == 1 && ay == -1) && CK(green > 40);
    w.beamClick();
    w.draw(fb.data());
    const bool fired = CK(w.kingpinOut()) && CK(w.kingpinDistance() == 200);
    w.toggleWinch();  // refused while the kingpin is out
    const bool stays = CK(w.winchOn());
    int maxDist = 0;
    for (int i = 0; i < 3000 && w.kingpinOut(); ++i) {
      w.update(0.02f);
      maxDist = std::max(maxDist, w.kingpinDistance());
    }
    const bool flew = CK(maxDist > 1000 && maxDist <= 3020) && CK(!w.kingpinOut());
    w.toggleWinch();
    const bool off = CK(!w.winchOn());
    // docking device out: docking camera with the same cross; the winch mode retracts it again (FUN_004bef40(1, 0))
    const bool dev = w.toggleDockingDevice();
    std::fill(fb.begin(), fb.end(), uint16_t(0));
    w.draw(fb.data());
    int green2 = 0;
    for (uint16_t v : fb) green2 += v == 0x0640;
    // A185: FUN_0043b350 renders the display with the frame stamp + 1, so the sprites set their point
    // lights again with the display's projection and the display is lit by them
    size_t dispLights = 0, mainLights = 0;
    {
      World::Graphics gl;
      gl.lights = true;
      w.setGraphics(gl);
      const Vec3 ahead = w.subPos() + Vec3{std::sin(w.subYaw()), 0, std::cos(w.subYaw())} * 3000.0f;
      w.spawnEffect("OBJECT\\EXPL\\EXPL.BI", ahead, 200, 100, true);
      w.draw(fb.data());
      dispLights = w.displayLightCount();
      mainLights = w.pointLightCount();
      for (int i = 0; i < 1000 && w.effectsActive(); ++i) w.update(0.02f);
    }
    w.toggleWinch();
    const bool dockCam = CK(dev) && CK(green2 > 40) && CK(dispLights == 1) && CK(mainLights == 1) && CK(w.winchOn() && !w.dockingDevice());
    winchOk = CK(outside) && CK(on) && CK(display) && CK(fired) && CK(stays) && CK(flew) && CK(off) && CK(dockCam);
  }
  // FUN_005339c0: the screens opened from the sea keep Movers_Tick as a 200-ms timer - the SARAC moves on, the camera
  // stands (no sea frame), the inputs are reset (FUN_0043eb80); FUN_004ec240 0x16: views now, screens after the sea
  if (section({"seaTimer"})) {
    World w(*vfs), w2(*vfs);
    for (World* x : {&w, &w2}) {
      x->setPose(300.5f, 300.5f, 3000, 0, 0);
      x->subAction(SubAction::ThrottleUp, true);
      for (int i = 0; i < 100; ++i) x->update(0.02f);
      x->releaseInputs();
    }
    w2.backgroundTick(0.2f);
    w2.backgroundTick(1.0f);
    const Vec3 ref = w2.subPos();
    const Vec3 p0 = w.subPos(), c0 = w.camera().pos;
    w.releaseInputs();
    w.backgroundTick(0.2f);
    const Vec3 p1 = w.subPos(), c1 = w.camera().pos;
    const float moved = std::hypot(p1.x - p0.x, p1.z - p0.z);
    const bool camStill = c1.x == c0.x && c1.y == c0.y && c1.z == c0.z;
    w.backgroundTick(5.0f);  // at most 50 steps of 20 ms (FUN_00499bd0)
    const Vec3 p2 = w.subPos();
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
    World w(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.setView(World::View::Cockpit);
    w.update(0.02f);
    auto damage = [&] {
      long sum = 0;
      for (int sl = 0; sl < int(fa.player.ship.defs().size()); ++sl)
        if (const auto* d = fa.player.ship.device(sl)) sum += d->damage;
      return sum;
    };
    const int c0 = fa.player.credits;
    w.cheat(CheatWords::kCredits);  // without the debug flag: nothing
    const bool locked = CK(fa.player.credits == c0) && CK(!w.debugFlag());
    w.cheat(CheatWords::kDebug);
    w.cheat(CheatWords::kCredits);
    const bool credits = CK(w.debugFlag()) && CK(fa.player.credits == 50000000);
    const long d0 = damage();
    w.cheat(CheatWords::kInvulnerable);
    w.cheat(CheatWords::kHitFirst + 1);
    const bool inv = CK(w.invulnerable()) && CK(damage() == d0);
    w.cheat(CheatWords::kInvulnerable);
    w.cheat(CheatWords::kHitFirst + 1);
    const bool hit = CK(!w.invulnerable()) && CK(damage() > d0);
    const int items0 = cargo::itemCount(fa.player);
    w.cheat(CheatWords::kFillCargo);
    int bronnis = 0;
    for (int b = 0; b < int(fa.player.cargo.size()); ++b)
      if (cargo::anchorOf(fa.player, b) == b && fa.player.cargo[size_t(b)] == 0x28) ++bronnis;
    const bool fill = CK(bronnis > 0) && CK(cargo::itemCount(fa.player) == items0 + bronnis);
    w.cheat(CheatWords::kRefineryFast);
    const bool fast = kLevelDelayS[0] == 10 && kLevelDelayS[1] == 60 && kLevelDelayS[4] == 60;
    w.cheat(CheatWords::kRefineryFast);
    const bool slow = kLevelDelayS[1] == 10800 && kLevelDelayS[4] == 86400;
    const int startDelays[5] = {10, 1800, 3600, 5400, 7200};
    std::copy(startDelays, startDelays + 5, kLevelDelayS);  // (other sections)
    // debug keys: jumps to an outpost (ground + 1000), a refinery (100 m west, facing +x), a city side
    w.debugNextOutpost();
    const Outpost& o0 = w.outposts()[0];
    const Vec3 po = w.subPos();
    const bool outpost = CK(po.x == float(o0.x) && po.z == float(o0.z)) && CK(std::fabs(po.y - w.groundHeight(po.x, po.z) - 1000) < 1);
    w.debugNextRefinery();
    const Refinery& r0 = w.refineries().refineries[0];
    const Vec3 pr = w.subPos();
    const bool refinery = CK(pr.x == float(r0.x) - 10000 && pr.z == float(r0.z)) && CK(std::fabs(w.subYaw() - 1.5707963f) < 0.01f);
    w.debugNextStartPlace();
    const bool start = CK(w.debugStartPlace() == 1) && CK(!w.insideObject(w.subPos()));
    std::vector<uint16_t> fb(640 * 480, 0), fb2(640 * 480, 0);
    w.debugNextOutpost();  // the next outpost: its building in view
    w.update(0.02f);
    w.setView(World::View::External);
    w.draw(fb.data());
    w.debugToggleBoxes();
    w.draw(fb2.data());
    int boxPx = 0;
    int groundPx = 0;  // FUN_00539060: ground facet outlines in 0x000C (t257)
    for (size_t i = 0; i < fb.size(); ++i) {
      boxPx += fb2[i] == 0x000E && fb[i] != 0x000E;
      groundPx += fb2[i] == 0x000C && fb[i] != 0x000C;
    }
    std::printf("cheats: %d bronnis, %d box pixels, %d ground outline pixels\n", bronnis, boxPx, groundPx);
    // list box colours (FUN_004b2160 asm 0x4b2190): n = 1 -> RGB(95, 31, 31), n = 4 -> RGB(31, 31, 223)
    const bool boxes = CK(w.debugBoxes()) && CK(boxPx > 100) && CK(groundPx > 100) && CK(w.debugLinesQueued() == 0) &&
                       CK(World::debugBoxColour(1) == 22755) && CK(World::debugBoxColour(4) == 6395) &&
                       CK(World::debugBoxColour(8) == ((31 >> 3) << 11 | (95 >> 2) << 5 | (31 >> 3)));
    w.cheat(CheatWords::kDestroy);
    for (int i = 0; i < 5; ++i) w.update(0.02f);
    const bool destroyed = CK(w.destroyed()) && CK(w.inCapsule());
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
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    auto has = [](const std::vector<World::FfCmd>& v, uint32_t bit, int mode, int dir = -2) {
      for (const World::FfCmd& c : v)
        if (c.bit == bit && c.mode == mode && (dir == -2 || c.dir == dir)) return true;
      return false;
    };
    w.update(0.02f);  // option off: nothing
    const bool off = CK(w.takeFfCmds().empty());
    w.setForceFeedback(true, true);
    w.update(0.02f);  // standing: FUN_004bbd50 starts 1 (v < 60) and stops it again (v == 0)
    const std::vector<World::FfCmd> t1 = w.takeFfCmds();
    const bool slow = CK(has(t1, 1, 1)) && CK(has(t1, 1, 2)) && CK(!(w.ffFlags() & 1));
    w.debugDamageShip(30, 1);
    w.debugDamageShip(60, 5);
    const std::vector<World::FfCmd> t2 = w.takeFfCmds();
    const bool hit = CK(has(t2, 0x100, 1, 0)) && CK(has(t2, 0x200, 1, 27000));
    w.teleportTo(310000, 310000, 10);
    const std::vector<World::FfCmd> t3 = w.takeFfCmds();
    const bool arrived = w.takeTeleportArrival();
    w.teleportFadeDone();
    const bool tele = CK(t3.size() == 2 && t3[0].mode == 0 && has(t3, 0x20, 1)) && CK(arrived) &&
                      CK(!w.takeTeleportArrival()) && CK(has(w.takeFfCmds(), 0x20, 2));
    w.dockRefinery();
    const std::vector<World::FfCmd> t4 = w.takeFfCmds();
    const bool dock = CK(t4.size() == 2 && t4[0].mode == 0 && has(t4, 0x40, 1)) && CK(w.ffFlags() == 0);
    // hull health 25..49 -> 4, below 25 -> 8 (FUN_004bfa90)
    for (int i = 0; i < 400 && w.lifePercent() >= 50; ++i) w.debugDamageShip(8, 1 + i % 6);
    w.takeFfCmds();
    w.update(0.02f);
    const int life = w.lifePercent();
    // original order: at a depth below 4000 m the depth check stops effect 4 again in the same call
    const std::vector<World::FfCmd> t5 = w.takeFfCmds();
    const bool hull = CK(life < 50) && CK(life > 24 ? has(t5, 4, 1) && has(t5, 4, 2) && !(w.ffFlags() & 4)
                                                  : (w.ffFlags() & 8) != 0);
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
      World w(*vfs);
      std::vector<uint16_t> fb(640 * 480);
      World::Graphics g;
      g.visualEffects = false;  // (the floating particles are drawn afterwards at full resolution, FUN_005365c0)
      g.resolution = 3;
      w.setGraphics(g);
      w.setView(World::View::Forward);  // (the cabin picture of F2 is drawn afterwards at full resolution)
      w.draw(fb.data());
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
      w.setGraphics(g);
      w.draw(fb.data());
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
      World w(*vfs);
      std::vector<uint16_t> fb(640 * 480);
      World::Graphics g;  // (decoration only with "visual effects", FUN_00542390)
      w.setView(World::View::External);
      int bestPlain = 0, tOn = 0, tOff = 0, pOn = 0, pOff = 0;
      const float poses[][2] = {{300, 300}, {200, 200}, {400, 250}, {250, 420}, {150, 330}, {350, 150}};
      for (const auto& p : poses) {
        w.setPose(p[0], p[1], 600, 30, -20);
        g.objectTextures = true;
        w.setGraphics(g);
        w.draw(fb.data());
        int t1, p1, t2, p2;
        w.debugFacetCounts(t1, p1);
        g.objectTextures = false;
        w.setGraphics(g);
        w.draw(fb.data());
        w.debugFacetCounts(t2, p2);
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
    World w(*vfs);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    const bool start = w.orbitYaw() == 0 && w.orbitPitch() == 0x37 && w.orbitDist() == 2000;
    w.setOrbitKey(0, true);
    for (int i = 0; i < 50; ++i) w.update(0.02f);  // cockpit view: no effect
    const bool cockpitNone = w.orbitYaw() == 0;
    w.setView(World::View::External);
    for (int i = 0; i < 50; ++i) w.update(0.02f);
    const int yaw1 = w.orbitYaw();
    w.setOrbitKey(0, false);
    w.setOrbitKey(3, true);
    for (int i = 0; i < 300; ++i) w.update(0.02f);
    const int far = w.orbitDist();
    w.setOrbitKey(3, false);
    w.setOrbitKey(2, true);
    for (int i = 0; i < 300; ++i) w.update(0.02f);
    const int nearD = w.orbitDist();
    // FUN_00456d00: minimum (r * 14) / 10, r = object +0x18 (max point distance via the table root FUN_00575e24)
    const int rad = w.objectRadius();
    orbitOk = CK(start) && CK(cockpitNone) && CK(yaw1 == -250) && CK(far == 20000) && CK(nearD == rad * 14 / 10) && CK(rad > 0);
    std::printf("orbit camera: start %d, cockpit unaffected %d, yaw after 1 s %d, max distance %d, min distance %d\n",
                start, cockpitNone, yaw1, far, nearD);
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
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 300000, 0, 0);  // far above the water surface -> clamped
    w.update(0.02f);
    const bool clamped = std::abs(w.subPos().y - (w.seaLevel() + 29500)) < 1 && w.depth() == 500;
    const int hull0 = fe.player.ship.hullPercent();
    // FUN_00443170/FUN_00443280: a device crossing a 10000 damage step is highlighted until the next status redraw
    // (another change, a cargo change, the status mode)
    bool highlightOk = false;
    {
      fe.player.ship.takeDamage(300000, 1);
      w.update(0.02f);
      const int h1 = w.statusHighlights();
      for (int i = 0; i < 100; ++i) w.update(0.02f);  // 2 s later: still highlighted (no redraw)
      const int h2 = w.statusHighlights();
      const int freeBay = int(std::find(fe.player.cargo.begin(), fe.player.cargo.end(), -1) - fe.player.cargo.begin());
      if (freeBay < int(fe.player.cargo.size())) fe.player.cargo[size_t(freeBay)] = 30;  // cargo change -> redraw
      w.update(0.02f);
      const int h3 = w.statusHighlights();
      if (freeBay < int(fe.player.cargo.size())) fe.player.cargo[size_t(freeBay)] = -1;
      highlightOk = h1 > 0 && h2 == h1 && h3 == 0;
      std::printf("status highlight: after damage %d, 2 s later %d, after a cargo change %d\n", h1, h2, h3);
      fe.player.ship.repairAll();
      w.update(0.02f);
    }
    int hits = 0;  // damage steps (FUN_004bf650: 6 points each; no text in the original)
    auto totalDamage = [&] {
      long long sum = 0;
      for (const auto& [slot, d] : fe.player.ship.damageState()) sum += d;
      return sum;
    };
    long long dmgPrev = totalDamage();
    for (int i = 0; i < 300; ++i) {  // 6 s at the surface
      w.update(0.02f);
      const long long dmgNow = totalDamage();
      if (dmgNow > dmgPrev) ++hits;
      dmgPrev = dmgNow;
    }
    const int hull1 = fe.player.ship.hullPercent();
    w.setPose(300.5f, 300.5f, 1000, 0, 0);  // normal depth: no damage for an hour of rest
    w.update(0.02f);
    const int gapNormal = w.applySessionGapDamage(3600000);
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
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setPose(300.5f, 300.5f, 1000, 0, 0);
    Player& p = fe.player;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    bool ok = deep && burn && rep && damp && cargo::place(p, *deep, -1, 2) && cargo::place(p, *burn, -1, 2) && cargo::place(p, *rep, -1, 2);
    p.ship.setDamage(1, 50000);  // a damaged main engine for the repair artifact
    const int dmg0 = p.ship.device(1) ? p.ship.device(1)->damage : -1;
    for (int i = 0; i < 50; ++i) w.update(0.02f);  // 1 s
    const auto f1 = w.artifactFlags();
    const int db = int(std::find(p.cargo.begin(), p.cargo.end(), deep ? deep->id : -2) - p.cargo.begin());
    const int used = db < int(p.cargoFill.size()) ? p.cargoFill[size_t(db)] : -1;
    const int dmg1 = p.ship.device(1) ? p.ship.device(1)->damage : -1;
    const int expectRep = p.ship.device(1) ? p.ship.maxDamage(*p.ship.device(1)) * 1000 / 600000 : 0;
    const bool effects = f1.deepHull && f1.afterburner && f1.repair && used >= 980 && used <= 1020 &&
                         dmg0 - dmg1 >= expectRep - 50 && dmg0 - dmg1 <= expectRep + 50 &&
                         World::depthDamageRate(460000, 20, f1.deepHull) == 0;
    ok = ok && cargo::place(p, *damp, -1, 2);  // own damper: all effects suppressed
    for (int i = 0; i < 5; ++i) w.update(0.02f);
    const auto f2 = w.artifactFlags();
    const bool damped = !f2.deepHull && !f2.afterburner && !f2.repair;
    cargo::setFill(p, db, deep ? deep->artifactLifeMs - 10 : 0);  // nearly used up -> gone after the next tick
    for (int i = 0; i < 3; ++i) w.update(0.02f);
    const bool gone = std::count(p.cargo.begin(), p.cargo.end(), deep ? deep->id : -2) == 0;
    // FUN_00418d20: every installed artifact uses 3.0 power units per minute (+0xC0)
    LifeSupport::Input li;
    const ShipClass cls = w.shipClassData();
    const double e0 = LifeSupport::energyPerMinute(cls, li);
    li.artifacts = 2;
    const bool power = std::abs(LifeSupport::energyPerMinute(cls, li) - e0 - 6.0) < 1e-9;
    // ALIEN_DECODER in the cargo (FUN_00416cf0) switches font 1 from the alien font to plain text (FUN_004724d0)
    const bool noDec = !w.hasAlienDecoder();
    for (const auto& it : cat.items)
      if (it.keyword == "ALIEN_DECODER") cargo::place(p, it);
    const bool dec = w.hasAlienDecoder();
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
    for (int i = 0; i < 110; ++i) w.update(0.02f);  // past the 2000 ms cool-down
    w.fireKey();
    const std::string antiMsg = w.popMessage();
    for (int c : p.cargo) if (const CatalogItem* it = cat.find(c); it && it->artifact != CatalogItem::Artifact::None) ++artsAfter;
    const int spark0 = w.debugSparkMs();
    for (int i = 0; i < 25; ++i) w.update(0.02f);
    int sparks = 0;
    for (const auto& e : w.debugEffects()) sparks += e.op == 1 && e.size == 100 && e.frameMs == 50;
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
    World w(*vfs);
    w.setCargo(&p.cargo);
    w.setPlayer(&p);
    w.setShip(&p.ship);
    w.setPose(300.5f, 300.5f, 1000, 0, 0);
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
    for (int i = 0; i < 101; ++i) w.update(0.02f);  // past the 2000 ms cool-down of FUN_0042aed0
    const bool at0 = w.debugCloaked();
    w.fireKey();
    w.update(0.02f);
    const bool afterShot = !w.debugCloaked();
    int ticks = 1;
    while (!w.debugCloaked() && ticks < 4000) { w.update(0.02f); ++ticks; }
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
    World w(*vfs);
    std::vector<uint16_t> fb(640 * 480);
    w.setView(World::View::External);
    int bestCull = 0, tOn = 0, tOff = 0, offCull = -1;
    const float poses[][2] = {{300, 300}, {200, 200}, {400, 250}, {250, 420}, {150, 330}, {350, 150}};
    for (const auto& p : poses) {
      w.setPose(p[0], p[1], 600, 30, -20);
      w.debugSetBackfaceCulling(true);
      w.draw(fb.data());
      int t1, p1, t2, p2;
      w.debugFacetCounts(t1, p1);
      const int c1 = w.debugCulledFacets();
      w.debugSetBackfaceCulling(false);
      w.draw(fb.data());
      w.debugFacetCounts(t2, p2);
      if (c1 > bestCull) { bestCull = c1; tOn = t1 + p1; tOff = t2 + p2; offCull = w.debugCulledFacets(); }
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
