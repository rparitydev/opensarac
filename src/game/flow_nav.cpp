// FrontEnd (game/flow.h), navigation computer: map, heights, teleporter and autopilot.
#include "game/flow.h"
#include "game/flow_internal.h"
#include "core/portable.h"
#include "game/private_chat.h"
#include "game/itemhelp.h"
#include "game/moneylog.h"
#include "core/city.h"
#include "core/fixmath.h"
#include "core/textfile.h"
#include "game/lifesupport.h"
#include "game/cargo.h"
#include <cstdio>
#include <ctime>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <cctype>
#include <sys/stat.h>
#include "core/vfs.h"

namespace sarac {
using namespace flow_detail;


void FrontEnd::mapToWorld(int px, int py, float& x, float& z) {
  // FUN_004a1870 (click relative to the map widget) + FUN_004a0d70 (map size +0xC / +0x10 = 450 x 450):
  // x = (px - W/2) * 0x400000 / W, z = (H/2 - py) * 0x400000 / H, integer (truncated toward zero)
  constexpr int W = 450, H = 450;
  x = float((px - W / 2) * 0x400000 / W);
  z = float((H / 2 - py) * 0x400000 / H);
}

void FrontEnd::worldToMap(float x, float z, int& px, int& py) {
  const int col = (int(std::floor(x / 4096.0f)) + 512) & 1023, row = (512 - int(std::floor(z / 4096.0f)) - 1) & 1023;
  px = col * 450 / 1024;
  py = row * 450 / 1024;
}

void FrontEnd::openNavMsg(int code, const std::string& arg) {
  auto d = loadDialog(vfs_, "DLG\\NAVIG\\VAR_DLG.DLG");
  if (!d) return;
  navMsg_ = std::make_unique<NavMsg>();
  navMsg_->code = code;
  navMsg_->arg = arg;
  DialogView& v = navMsg_->view;
  v.dlg = std::move(*d);
  // FUN_004d7560 event 0x0D: a message (code < 0x21, 0x2D, 0x31) hides button 11 (Abbrechen), a question the grey
  // picture 10; all texts 0x14..0x36 hidden, then 0x14 alone, code..code+3 (codes outside 0x15..0x18 below 0x2D) or
  // code..code+1, plus 0x33/0x34 (0x17), 0x35 (0x15), 0x36 (0x31)
  const bool info = code < 0x21 || code == 0x2d || code == 0x31;
  v.hidden.insert(info ? 11 : 10);
  for (int id = 0x14; id < 0x37; ++id) v.hidden.insert(id);
  auto show = [&](int id) { v.hidden.erase(id); };
  if (code == 0x14) show(0x14);
  else if ((code < 0x15 || code > 0x18) && code < 0x2d) for (int id = code; id < code + 4; ++id) show(id);
  else for (int id = code; id < code + 2; ++id) show(id);
  if (code == 0x17) { show(0x33); show(0x34); }
  else if (code == 0x15) show(0x35);
  else if (code == 0x31) show(0x36);
  // the argument is appended as "%s %s" to the text widget of the code (leading spaces of its text removed)
  int target = 0;
  switch (code) {
    case 0x15: target = 0x35; break;
    case 0x17: target = 0x34; break;
    case 0x19: target = 0x1c; break;
    case 0x1d: target = 0x20; break;
    case 0x25: target = 0x27; break;
    case 0x31: target = 0x36; break;
    default: break;
  }
  if (target && !arg.empty())
    for (const Widget& w : v.dlg.widgets)
      if (w.id == target) {
        std::string t = w.texts.empty() ? "" : w.texts[0];
        t.erase(0, t.find_first_not_of(' ') == std::string::npos ? t.size() : t.find_first_not_of(' '));
        v.textOverride[target] = t + " " + arg;
      }
}

void FrontEnd::closeNavMsg(int id) {
  if (!navMsg_) return;
  const int code = navMsg_->code;
  navMsg_.reset();
  navMsgPressed_ = -1;
  // TELEPORT FUN_004db770 event 0x2E: the dangerous-depth question (0x29) answered with Ok (DAT_0062009c == 6) jumps
  // without the credits check and without paying (y = height + ground, FUN_004c2e70); the 2000 ms timer
  // FUN_004997a0 for 0x17/0x1D/0x29 only triggers redraws (OpenSARAC redraws every frame)
  if (nav.teleport && code == 0x29 && id == 6) {
    nav.height = navHeightValue_;
    teleportConfirmed = true;
    enter(State::World);
  }
  if (!nav.teleport && !nav.camera && !nav.dormant) {
    // AUTOPILO FUN_004d97d0 event 0x2E: 0x14 ("no photos") releases button 8; the questions 0x21 (depth) / 0x25
    // (city) answered with Ok press "Ok" (6) again - the answered flag skips that check -, otherwise both flags clear
    if (code == 0x14 && view_) view_->selected = navListView_ ? 8 : -1;
    if (code == 0x21 || code == 0x25) {
      if (id == 6) autopilotOk();
      else navAskedDepth_ = navAskedCity_ = false;
    }
  }
}

void FrontEnd::commitNavHeight(int key) {
  // FUN_004db770 / FUN_004d97d0 case 0x25 (not for Esc 0x1B): digits -> value = atol, field rewritten "%ld", lines
  // refreshed; otherwise (key != 0) OK box 613 and value 10 (TELEPORT) / 20 (AUTOPILO) (the field keeps its text)
  if (key == kKeyEscape) return;
  bool digits = true;
  for (char c : navHeightText_)
    if (c != ' ' && !(c >= '0' && c <= '9')) digits = false;
  if (digits) {
    navHeightValue_ = std::atoi(navHeightText_.c_str());
    navHeightText_ = std::to_string(navHeightValue_);
    if (view_) view_->textOverride[26] = navHeightText_;
    if (nav.teleport) refreshTeleportInfo();
    else refreshAutopilotInfo();
  } else if (key != 0) {
    showOkBox(catalog_.text(613));
    navHeightValue_ = nav.teleport ? 10 : 20;
  }
}

// FUN_004d9390 in integer arithmetic: target wrapped to the nearest torus copy (FUN_004c47c0 / FUN_004c4840),
// course from the horizontal vector (|v| < 50 -> v * 50, normalised to 1024 by FUN_005536d0 / FUN_00575e98, angle
// FUN_0047b1a0(z) = 0x100 - asin table, x < 0 -> 0x400 - angle, * 360 / 1024, 360 -> 0; none for |v| = 0); distance
// = FUN_00575e72(dx, h * 100 + ground - y, dz) / 100 m; cost = distance / 10 (FUN_004d9370)
FrontEnd::TeleportLine FrontEnd::teleportLine(int h) const {
  const int g = int(nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY);
  return sarac::teleportLine(int(nav.playerX), int(nav.playerY), int(nav.playerZ), int(nav.navX), int(nav.navZ), g, h,
                             nav.worldW, nav.worldD);
}

void FrontEnd::navDepthLines() {
  // FUN_004d8940: 30 depth (61 + " -", or " %ld m" = (sea + (300 - h) * 100 - ground) / 100 for a target with h >= 4
  // within the allowed maximum (sea - ground + 0x733C) / 100), 29 height (62 + " %ld m") only with ECX
  // (DAT_0064328c: AUTOPILO camera-list view; TELEPORT: camera chosen)
  if (!view_) return;
  const float g = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
  const int h = navHeightValue_;
  std::string depth = catalog_.text(61);
  if (nav.navSet && nav.ground && h >= 4 && h <= int(((nav.sea - g) + 0x733c) / 100))
    depth += " " + std::to_string(int((nav.sea + float(300 - h) * 100.0f - g) / 100)) + " " + catalog_.text(60);
  else
    depth += " -";
  view_->textOverride[30] = depth;
  if (nav.teleport ? nav.camera : navListView_)
    view_->textOverride[29] = catalog_.text(62) + " " + std::to_string(h) + " " + catalog_.text(60);
}

void FrontEnd::refreshTeleportInfo() {
  // FUN_004d9390: 31 course (text 63 + " %d " + 66), 32 distance (64 + " %ld " + 60, 3D in m), 35 cost (375 + ": " +
  // 366 "%ld Credits", distance / 10 = FUN_004d9370); without a target only the labels; 29/30 FUN_004d8940
  if (!view_) return;
  navDepthLines();
  const int h = navHeightValue_;
  const TeleportLine tl = teleportLine(h);
  std::string course = catalog_.text(63);
  if (nav.navSet && tl.course >= 0) course += " " + std::to_string(tl.course) + " " + catalog_.text(66);
  view_->textOverride[31] = course;
  view_->textOverride[32] =
      nav.navSet ? catalog_.text(64) + " " + std::to_string(tl.distance) + " " + catalog_.text(60) : catalog_.text(64);
  std::string cost = catalog_.text(375) + ": ";
  if (nav.navSet) {
    char buf[64];
    std::snprintf(buf, sizeof buf, catalog_.text(366).c_str(), long(tl.cost));
    cost += buf;
  }
  view_->textOverride[35] = cost;
  char cred[96];  // FUN_004db770: sprintf(DAT_00643218, text 284 "Deine Credits: %ld", credits) -> STATIC_TEXT 36
  std::snprintf(cred, sizeof cred, catalog_.text(284).c_str(), long(player.credits));
  view_->textOverride[36] = cred;
}

void FrontEnd::refreshAutopilotInfo() {
  // FUN_004d8940 (29/30) + FUN_004d8e80 (31..33); without a point (DAT_006432b4) only the labels 63 / 64 / 65
  if (!view_) return;
  navDepthLines();
  std::string course = catalog_.text(63), dist = catalog_.text(64), time = catalog_.text(65);
  if (nav.navSet) {
    const int h = navHeightValue_;
    const TeleportLine tl = teleportLine(h);  // same course / 3D distance as FUN_004d9390 (FUN_004c47c0 wrap)
    const int px = int(nav.playerX), py = int(nav.playerY), pz = int(nav.playerZ);
    int tx = int(nav.navX), tz = int(nav.navZ);
    if (tx - px > nav.worldW / 2) tx -= nav.worldW;
    else if (tx - px < -(nav.worldW / 2)) tx += nav.worldW;
    if (tz - pz > nav.worldD / 2) tz -= nav.worldD;
    else if (tz - pz < -(nav.worldD / 2)) tz += nav.worldD;
    const int len = fx::length2(tx - px, tz - pz);  // local_c0 (before the * 50 of short vectors)
    const int crs = tl.course >= 0 ? tl.course : 0;
    if (tl.course >= 0) course += " " + std::to_string(tl.course) + " " + catalog_.text(66);
    dist += " " + std::to_string(tl.distance) + " " + catalog_.text(60);
    // own heading: FUN_0047b1a0(forward z +0x88), forward x +0x80 < 0 -> 0x400 - a, * 360 / 1024, 360 -> 0
    int own = fx::acos1024(nav.fwdZ);
    if (nav.fwdX < 0) own = 0x400 - own;
    own = own * 0x168 / 1024;
    if (own == 0x168) own = 0;
    int turn = std::abs(own - crs);
    if (turn > 0xb4) turn = 0x168 - turn;
    int t = turn / 10 + 5;  // s: 10 degrees per second + 5 (asm 0x4d91c6)
    bool stars = false;
    if (len > 4000) {
      // speed: FUN_004bc370(+0x230) (full throttle), or the current throttle +0x15C when the running autopilot (no
      // new point in this screen) is in phase 4 (throttle 0 -> no travel time); 0 cm/s -> "*****"
      int v = -1;
      if (nav.autopilotOn && !navNewPoint_ && nav.apPhase == 4) { if (nav.throttle != 0) v = nav.vThrottle; }
      else v = nav.vFull;
      if (v == 0) stars = true;
      else if (v > 0) t += len / v;
    }
    if (stars) {
      time += "*****";
    } else {
      if (nav.moving && !nav.autopilotOn) t += 15;  // +0x154 != 0 without autopilot: stop first
      const int g = int(nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY);
      t += std::abs(h * 100 + g - py) / 2000;  // height difference at 20 m/s
      char buf[64];
      std::snprintf(buf, sizeof buf, " %d%s %02d%s", t / 60, catalog_.text(69).c_str(), t % 60, catalog_.text(70).c_str());
      time += buf;
    }
  }
  view_->textOverride[31] = course;
  view_->textOverride[32] = dist;
  view_->textOverride[33] = time;
}

void FrontEnd::setNavListView(bool on) {
  // FUN_004daf70: list view (ECX 1) shows 34 "Wähle Foto:", the photo list 35, 7 "Betrachte" and the height line 29,
  // hides the input 26 with its labels 27/28 and the hint 38/39; button 8 drawn pressed (+0x34 = 1); without a
  // point the last chosen photo DAT_006432b8 is selected (FUN_00566400). ECX 0: the reverse, input = "%ld" height.
  if (!view_) return;
  navListView_ = on;
  for (int id : {34, 35, 7, 29}) on ? (void)view_->hidden.erase(id) : (void)view_->hidden.insert(id);
  for (int id : {26, 27, 28, 38, 39}) on ? (void)view_->hidden.insert(id) : (void)view_->hidden.erase(id);
  view_->selected = on ? 8 : -1;
  if (on) {
    if (view_->focusInput == 26) view_->focusInput = -1;
    if (!nav.navSet && navPhotoIdx_ >= 1 && navPhotoIdx_ <= int(nav.cameras.size())) {
      selectedCamera = navPhotoIdx_ - 1;
      view_->lineHighlight[35] = selectedCamera;
    }
  } else {
    navHeightText_ = std::to_string(navHeightValue_);
    view_->textOverride[26] = navHeightText_;
  }
  refreshAutopilotInfo();
}

namespace {
// FUN_00422590 (ECX x0, EDX w, z0, d, p, q): a point strictly inside the rectangle, or the segment p-q crossing one of
// its four sides between the corners (sign change of the cross products, doubles)
bool segmentHitsRect(int x0, int w, int z0, int d, const int p[2], const int q[2]) {
  if (x0 < p[0] && p[0] < x0 + w && z0 < p[1] && p[1] < d + z0) return true;
  if (x0 < q[0] && q[0] < x0 + w && z0 < q[1] && q[1] < d + z0) return true;
  const double ddx = double(q[0] - p[0]), ddz = double(q[1] - p[1]);
  auto sides = [](double a, double b) { return (a > 0 && b < 0) || (a < 0 && b > 0); };
  for (const int xs : {x0, x0 + w})
    if ((p[0] < xs && xs < q[0]) || (xs < p[0] && q[0] < xs)) {
      const double base = double(xs - p[0]) * ddz;
      if (sides(base - double(z0 - p[1]) * ddx, base - double(z0 + d - p[1]) * ddx)) return true;
    }
  for (const int zs : {z0, z0 + d})
    if ((p[1] < zs && zs < q[1]) || (zs < p[1] && q[1] < zs)) {
      const double base = ddx * double(zs - p[1]);
      if (sides(double(x0 - p[0]) * ddz - base, double(x0 + w - p[0]) * ddz - base)) return true;
    }
  return false;
}

// FUN_00421e30 (ECX city): both points clamped to the world (+-W/2, +-D/2); a way over the world edge (|dx| > W/2)
// is split at the edge (crossing point by linear interpolation, __ftol) and the rest tested from the opposite edge
bool wayHitsCity(const FrontEnd::NavInfo::CityRect& c, const int p0[2], const int q0[2], int W, int D) {
  const int hw = W >> 1, hd = D >> 1;
  int p[2] = {std::clamp(p0[0], -hw, hw), std::clamp(p0[1], -hd, hd)};
  int q[2] = {std::clamp(q0[0], -hw, hw), std::clamp(q0[1], -hd, hd)};
  const bool b1 = hw < p[0] - q[0];
  if (b1) q[0] += W;
  const bool b2 = hw < q[0] - p[0];
  if (b2) q[0] -= W;
  const bool b3 = hd < p[1] - q[1];
  if (b3) q[1] += D;
  const bool b4 = hd < q[1] - p[1];
  if (b4) q[1] -= D;
  int zE = q[1], xE = q[0];
  if (b1 && p[0] != q[0]) zE = int(double(hw - p[0]) * double(q[1] - p[1]) / double(q[0] - p[0])) + p[1];
  if (b2 && p[0] != q[0]) zE = p[1] - int(double(hw + p[0]) * double(q[1] - p[1]) / double(q[0] - p[0]));
  if (b3 && p[1] != q[1]) xE = int(double(hd - p[1]) * double(q[0] - p[0]) / double(q[1] - p[1])) + p[0];
  if (b4 && p[1] != q[1]) xE = p[0] - int(double(hd + p[1]) * double(q[0] - p[0]) / double(q[1] - p[1]));
  auto hit = [&](const int a[2], const int b[2]) { return segmentHitsRect(c.x, c.w, c.z, c.d, a, b); };
  if ((b1 || b2) && (!b4 || -hd <= zE) && (!b3 || zE <= hd)) {
    const int e[2] = {b1 ? hw : -hw, zE}, o[2] = {b1 ? -hw : hw, zE};
    return hit(p, e) || wayHitsCity(c, o, q0, W, D);
  }
  if (b3 || b4) {
    const int e[2] = {xE, b3 ? hd : -hd}, o[2] = {xE, b3 ? -hd : hd};
    return hit(p, e) || wayHitsCity(c, o, q0, W, D);
  }
  return hit(p0, q0);
}
}  // namespace

void FrontEnd::autopilotOk() {
  // FUN_004d97d0 case 0x1D button 6 (the AOL check FUN_004c4b60 needs DAT_00639768 - never in the single player)
  if (nav.silent) { showOkBox(catalog_.text(118) + "\n" + catalog_.text(125)); return; }  // "%s\n%s" 0x5CEC2C
  auto close = [this] { enter(State::World); };
  if (!nav.navSet) { close(); return; }  // DAT_006432b4 = 0
  if (nav.autopilotOn && !navNewPoint_ && navHeightAtOpen_ == navHeightValue_) { close(); return; }
  for (char c : navHeightText_)  // FUN_0057afb8: a non-digit (spaces allowed) -> OK box 613, height 20
    if (c != ' ' && !(c >= '0' && c <= '9')) { showOkBox(catalog_.text(613)); navHeightValue_ = 20; return; }
  const int h = std::atoi(navHeightText_.c_str());  // FUN_0057925b (atol)
  navHeightValue_ = h;
  if (h < 4) { openNavMsg(0x17, "4"); return; }  // " %d" 0x5CEC4C
  const float g = nav.ground ? nav.ground(nav.navX, nav.navZ) : nav.playerY;
  const int maxH = int(((nav.sea - g) + 0x733c) / 100);
  if (maxH < h) { openNavMsg(0x19, std::to_string(maxH)); return; }
  const float d = nav.sea + float(300 - h) * 100.0f - g;  // water depth below the target, 5000..390000 (DAT_005c718c)
  if ((d > 390000.0f || d < 5000.0f) && !navAskedDepth_) {
    if (!navAskedCity_) { navAskedDepth_ = true; openNavMsg(0x21, ""); return; }
  } else if (!navAskedCity_) {
    const int p[2] = {int(nav.playerX), int(nav.playerZ)}, q[2] = {int(nav.navX), int(nav.navZ)};
    for (const NavInfo::CityRect& c : nav.cityRects)  // DAT_00639700[0..5]: the way through a city -> question 0x25
      if (wayHitsCity(c, p, q, nav.worldW, nav.worldD)) { navAskedCity_ = true; openNavMsg(0x25, c.name); return; }
  }
  // y = height * 100 + ground; a running autopilot keeps going when the point did not change (DAT_00643280..88)
  if (nav.autopilotOn && nav.navX == navX0_ && nav.navZ == navZ0_ && h == navHeightAtOpen_) { close(); return; }
  nav.height = h;
  navConfirmed = true;  // FUN_004c5830
  close();
}

void FrontEnd::setCameras(const std::vector<Player::Camera>& c) {
  nav.cameras = c;
  if (!view_) return;
  std::vector<std::string> names;
  for (const auto& cam : c) names.push_back(cam.name);
  const int list = nav.camera ? 21 : nav.teleport ? 34 : 35;  // "Wähle Foto:" lists
  view_->linesOverride[list] = names;
  view_->lineScroll[list] = 0;
  if (selectedCamera >= int(c.size())) selectedCamera = -1;
  view_->lineHighlight[list] = selectedCamera;
  if (nav.camera) {  // 7 "Betrachte" / 9 "Lösche" only with cameras (FUN_004d60b0 case 0x1d)
    if (c.empty()) { view_->hidden.insert(7); view_->hidden.insert(9); }
    else { view_->hidden.erase(7); view_->hidden.erase(9); }
  }
}

void FrontEnd::openNavigation(const NavInfo& n) {
  selectedCamera = -1;
  cameraAddRequested = false;
  cameraDeleteRequested = cameraViewRequested = -1;
  cameraAddName.clear();
  nav = n;
  navConfirmed = false;
  teleportConfirmed = false;
  navHeightText_ = std::to_string(n.height);
  navHeightValue_ = n.height;
  if (!n.teleport && !n.camera && !n.dormant) {
    nav.navSet = n.worldNavSet;  // +0x308 / +0x314 / +0x31C (a point clicked before switching screens is dropped)
    nav.navX = n.worldNavX;
    nav.navZ = n.worldNavZ;
    nav.height = n.worldHeight;
    // FUN_004d97d0 case 0xD: DAT_00643210 = (target y - ground) / 100 with a point (+0x308), else 20; the flags
    // DAT_00643298 / DAT_006432a4 / DAT_006431fc cleared, the point kept in DAT_00643280..88
    navHeightValue_ = nav.navSet ? nav.height : 20;
    navHeightText_ = std::to_string(navHeightValue_);
    navHeightAtOpen_ = nav.navSet ? navHeightValue_ : -1;
    navNewPoint_ = navAskedDepth_ = navAskedCity_ = false;
    navListView_ = false;
    navX0_ = nav.navX;
    navZ0_ = nav.navZ;
  }
  navMsg_.reset();
  enter(State::Navigation);
}
}  // namespace sarac
