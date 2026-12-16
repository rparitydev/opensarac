#include "game/sub.h"
#include "game/torpedo_sim.h"
#include "game/joystick.h"

#include "core/fixmath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {
std::vector<ShipClass> loadShipClasses(const Vfs& vfs) {
  std::vector<ShipClass> out;
  auto lines = loadTextLines(vfs, vfs.local("TRN\\PLAYER.TXT"));
  if (!lines) return out;
  for (const std::string& raw : *lines) {
    std::istringstream ss(raw);
    std::string key;
    ss >> key;
    if (key == "SARAC") {
      out.emplace_back();
      ss >> out.back().model;
      continue;
    }
    if (out.empty()) continue;
    ShipClass& c = out.back();
    float a = 0, b = 0;
    if (key == "Name") {
      ss >> c.name;
      std::replace(c.name.begin(), c.name.end(), '_', ' ');  // FUN_004b4700 (non-Japanese)
    } else if (key == "Type") ss >> c.type;
    else if (key == "Cost") ss >> c.cost;
    else if (key == "Durability") ss >> c.durability;
    else if (key == "Manoeuvreability") ss >> c.manoeuvre;
    else if (key == "CargoType") ss >> c.cargoType;
    else if (key == "MinPlayerRank") ss >> c.minRank;
    else if (key == "NoisePercent") ss >> c.noisePercent;
    else if (key == "SensitivityPercent") ss >> c.sensitivityPercent;
    else if (key == "HitPointsFactor") ss >> c.hitPointsFactor;
    else if (key == "PowerUnitsThrustMaxPerMinute") ss >> c.powerThrustPerMin;
    else if (key == "OxygenUnitsPerMinute") ss >> c.oxygenPerMin;
    else if (key == "ActiveAccelDucts") ss >> c.ductIcons[0];
    else if (key == "ActiveStealthDucts") ss >> c.ductIcons[1];
    else if (key.size() > 7 && key.compare(key.size() - 2, 1, "_") == 0 && key.find("Armor_") != std::string::npos) {
      static const char* kTypes[] = {"LightArmor_", "MediumArmor_", "HardArmor_"};
      static const char kSides[] = "fkrltb";
      for (int t = 0; t < 3; ++t)
        if (key.rfind(kTypes[t], 0) == 0)
          for (int sd = 0; sd < 6; ++sd)
            if (key.back() == kSides[sd]) ss >> c.armorIcons[size_t(t)][size_t(sd)];
    }
    // integer conversions exactly as FUN_004b4700 (file values are integers)
    else if (key == "MaxSpeed" && (ss >> a)) { c.maxSpeedI = int(a) * 1000 / 36; c.maxSpeed = float(c.maxSpeedI); }
    else if (key == "MaxVertSpeed" && (ss >> a)) { c.maxVertSpeedI = int(a) * 1000 / 36; c.maxVertSpeed = float(c.maxVertSpeedI); }
    else if (key == "PitchAngle" && (ss >> a >> b)) {
      c.pitchMin = a; c.pitchMax = b; c.pitchMinI = int(a) * 0x1000 / 45; c.pitchMaxI = int(b) * 0x1000 / 45;
    } else if (key == "RollAngle" && (ss >> a >> b)) {
      c.rollMin = a; c.rollMax = b; c.rollMinI = int(a) * 0x1000 / 45; c.rollMaxI = int(b) * 0x1000 / 45;
    } else if (key == "RollPitchRate" && (ss >> a)) { c.rollPitchRate = a; c.rollPitchRateI = (int(a) << 5) / 100; }
    else if (key == "YawRate" && (ss >> a)) { c.yawRate = a; c.yawRateI = int(a); }
    else if (key == "ShopDialog") ss >> c.shopDialog;
    else if (key == "RepairDialog") ss >> c.repairDialog;
    else if (key == "ShopPirateDialog") ss >> c.shopPirateDialog;
    else if (key == "RepairPirateDialog") ss >> c.repairPirateDialog;
    else if (key == "CargoDialog") ss >> c.cargoDialog;
    else if (key == "TransferDialog") ss >> c.transferDialog;
    else if (key == "RefOwnerDialog") ss >> c.refOwnerDialog;
    else if (key == "RefCustomerDialog") ss >> c.refCustomerDialog;
    else if (key == "RefManPlantOwnerDialog") ss >> c.refManPlantDialog;
    else if (key == "DamageBmpName") ss >> c.damageBmp;
    else if (key == "DockingOn") { for (int& v : c.dockingOn) ss >> v; }
    else if (key == "LightCone") {
      ShipClass::LightCone lc;
      std::string rest;
      std::getline(ss, rest);
      char file[128] = {};
      if (std::sscanf(rest.c_str(), " %d %127s ( %d , %d , %d ) ( %d , %d , %d )", &lc.mask, file, &lc.pos[0],
                      &lc.pos[1], &lc.pos[2], &lc.dir[0], &lc.dir[1], &lc.dir[2]) == 8 &&
          c.lightCones.size() < 5) {
        lc.file = file;
        c.lightCones.push_back(lc);
      }
    }
    else if (key == "EnginesForward" || key == "EnginesBackward") {
      std::string rest;
      std::getline(ss, rest);
      auto& e = key == "EnginesForward" ? c.enginesForward : c.enginesBackward;
      std::sscanf(rest.c_str(), " ( %d , %d , %d ) ( %d , %d , %d )", &e[0][0], &e[0][1], &e[0][2], &e[1][0], &e[1][1],
                  &e[1][2]);
    }
    else if (key == "DockingCoord") {
      std::string rest;
      std::getline(ss, rest);
      int x = 0, y = 0, z = 0;
      if (std::sscanf(rest.c_str(), " ( %d , %d , %d )", &x, &y, &z) == 3) {
        c.dockingReach = float(z + 800);
        c.dockingCoord = {x, y, z};
      }
    }
  }
  return out;
}

namespace {
constexpr double kPi = 3.14159265358979323846;
int ftol(double v) { return int(v); }  // MSVC __ftol: truncation toward zero
int stepFor(int ms) { return ms < 0x14 ? 1 : ms / 0x14; }
}  // namespace

void Submarine::halt() {
  speedI_ = 0;
  speedMilli_ = 0;
  velI_[0] = velI_[1] = velI_[2] = 0;
  throttlePct_ = 0;
  engines = false;
  yawActive_ = false;
  syncFloats();
}

bool Submarine::steerOk() {
  if (!steerBase) return false;
  if (silentRunning) { silentRefused = true; return false; }
  return hasEnergy;
}

void Submarine::setAction(SubAction a, bool down, int ageMs) {
  if (down && !held_[int(a)]) {  // key down (WM_KEYDOWN without the repeat bit, FUN_0045b490 queue)
    pressed_[int(a)] = true;
    pressAge_[int(a)] = ageMs < 0 || ageMs > 20000 ? 0 : ageMs;
    pressSeq_[int(a)] = ++pressCounter_;
  }
  held_[int(a)] = down;
  if (!down) return;
  switch (a) {  // one-shot actions (key table modifier 0x8)
    case SubAction::Stop:  // "Schnell Stop" FUN_004be4b0: full reverse until stopped, then engines off
      if (!steerOk()) break;
      quickStop_ = true;
      throttlePct_ = -10;
      break;
    case SubAction::EngineToggle:  // FUN_004be330 / FUN_004be470
      engines = !engines;
      if (!engines) throttlePct_ = 0;
      break;
    case SubAction::Level:  // FUN_004bde40 "Ausgleich": level pitch and roll
      if (!steerOk()) break;
      fLevelPitch_ = fLevelRoll_ = true;
      break;
    default: break;
  }
}

void Submarine::setAngles(float yawRad, float pitchRad, float rollRad) {
  yawI_ = int(std::lround(yawRad / (2 * kPi) * 4096.0)) & 0xfff;
  pitchI_ = int(std::lround(pitchRad / (kPi / 4) * 4096.0));
  rollI_ = int(std::lround(rollRad / (kPi / 4) * 4096.0));
  syncFloats();
  updateMatrix();
}

void Submarine::towPose(const Vec3& p, float yawRad, float pitchRad, float rollRad, const Vec3& vel) {
  pos = p;
  velI_[0] = int(std::lround(vel.x));
  velI_[1] = int(std::lround(vel.y));
  velI_[2] = int(std::lround(vel.z));
  speedI_ = int(std::lround(std::sqrt(double(vel.x) * vel.x + double(vel.y) * vel.y + double(vel.z) * vel.z)));
  speedMilli_ = speedI_ * 1000.0;
  setAngles(yawRad, pitchRad, rollRad);
}

void Submarine::anglesFromOwnRows() {
  int sd[3], up[3], fw[3], a1 = 0, a2 = 0, a3 = 0;
  subAxes(yawI_, pitchI_, rollI_, sd, up, fw);
  anglesFromRows(sd, fw, a1, a2, a3);
  pitchI_ = a1 << 3;
  rollI_ = a2 << 3;
  yawI_ = a3;
  syncFloats();
  updateMatrix();
}

void Submarine::resetMotion() {
  throttlePct_ = 0;
  speedI_ = 0;
  speedMilli_ = 0;
  quickStop_ = false;
  yawInput_ = yawTimerL_ = yawTimerR_ = 0;
  yawActive_ = false;
  for (int& e : eng_) e = kNeutral;
  vSpeedI_ = 0;
  fPitchDown_ = fPitchUp_ = fRollLeft_ = fRollRight_ = fClimb_ = fSink_ = fLevelPitch_ = fLevelRoll_ = false;
  tPitchDown_ = tPitchUp_ = tRollLeft_ = tRollRight_ = tClimb_ = tSink_ = 0;
  syncFloats();
}

void Submarine::stopControls() {
  engines = false;
  throttlePct_ = 0;
  quickStop_ = false;
  yawInput_ = yawTimerL_ = yawTimerR_ = 0;
  yawActive_ = false;  // +0x2FC
  turning = false;     // +0x1A8
  fPitchDown_ = fPitchUp_ = fRollLeft_ = fRollRight_ = false;  // +0x2D4..+0x2E0 (climb/sink +0x2EC/+0x2F0 only with 1)
  fLevelRoll_ = true;    // +0x300 = 1
  fLevelPitch_ = false;  // +0x304 = 0
  tPitchDown_ = tPitchUp_ = tRollLeft_ = tRollRight_ = tClimb_ = tSink_ = 0;  // +0x2B4..+0x2D0
  pitchKey_ = rollKey_ = false;  // +0x2F4 / +0x2F8
  syncFloats();
}

void Submarine::frameInput(int ms) {
  // FUN_0048f2b0 (from the frame function FUN_00531580): ms = clock - clock of the previous call (0 the first time).
  // A key press calls its handlers at once with the age of the key event (FUN_0048edd0, ECX = clock - event time) and
  // marks the key "just pressed" (+4); the held loop skips such a key once (clears +4) and otherwise calls the
  // handlers without the once bit 8 with ECX = ms, only while ms < 3000. Release handlers (bit 0x10) do not exist.
  // events in queue order (oldest press first), then the held list, which FUN_004256b0 prepends to (newest first)
  int order[int(SubAction::Count)];
  for (int i = 0; i < int(SubAction::Count); ++i) order[i] = i;
  std::sort(order, order + int(SubAction::Count), [&](int x, int y) { return pressSeq_[x] < pressSeq_[y]; });
  bool justPressed[int(SubAction::Count)] = {};
  for (const int i : order)
    if (pressed_[i]) {
      pressed_[i] = false;
      justPressed[i] = true;
      heldHandler(SubAction(i), pressAge_[i]);
    }
  if (ms >= 3000) return;
  for (int k = int(SubAction::Count) - 1; k >= 0; --k) {
    const int i = order[k];
    if (held_[i] && !justPressed[i]) heldHandler(SubAction(i), ms);
  }
}

void Submarine::heldHandler(SubAction a, int ms) {
  switch (a) {  // all of them start with FUN_004bdce0
    case SubAction::ThrottleUp: case SubAction::ThrottleDown: case SubAction::Reverse: case SubAction::YawRight:
    case SubAction::YawLeft: case SubAction::NoseDown: case SubAction::NoseUp: case SubAction::RollRight:
    case SubAction::RollLeft: case SubAction::Climb: case SubAction::Sink:
      if (!steerOk()) return;
      break;
    default: break;
  }
  switch (a) {
    case SubAction::ThrottleUp:  // FUN_004be120 "Erhöhe Schub"
      if (!engines) engines = true;  // FUN_004be430
      throttlePct_ = std::min(100, throttlePct_ + stepFor(ms));
      quickStop_ = false;
      break;
    case SubAction::ThrottleDown:  // FUN_004be260 "Vermindere Schub": towards 0
      if (!engines) break;
      if (throttlePct_ < 1) {
        throttlePct_ += stepFor(ms);
        if (throttlePct_ >= 1) throttlePct_ = 0;
      } else {
        throttlePct_ -= stepFor(ms);
        if (throttlePct_ <= 0) throttlePct_ = 0;
      }
      quickStop_ = false;
      break;
    case SubAction::Reverse:  // FUN_004be1c0 "Erhöhe Umkehrschub"
      if (!engines) engines = true;
      throttlePct_ = std::max(-10, throttlePct_ - stepFor(ms));
      quickStop_ = false;
      break;
    case SubAction::YawRight: yawActive_ = true; yawTimerR_ = ms; yawTimerL_ = 0; break;  // FUN_004be0c0
    case SubAction::YawLeft: yawActive_ = true; yawTimerL_ = ms; yawTimerR_ = 0; break;   // FUN_004be0f0
    case SubAction::NoseDown:  // FUN_004bdd40 (num 8)
      pitchKey_ = fPitchDown_ = true; fLevelPitch_ = fPitchUp_ = false; tPitchDown_ = ms;
      break;
    case SubAction::NoseUp:  // FUN_004bdd80 (num 2)
      pitchKey_ = fPitchUp_ = true; fLevelPitch_ = fPitchDown_ = false; tPitchUp_ = ms;
      break;
    case SubAction::RollRight:  // FUN_004bddc0 (num 3)
      fLevelRoll_ = fLevelPitch_ = fRollLeft_ = false; rollKey_ = fRollRight_ = true; tRollRight_ = ms;
      break;
    case SubAction::RollLeft:  // FUN_004bde00 (num 1)
      fLevelRoll_ = fLevelPitch_ = fRollRight_ = false; rollKey_ = fRollLeft_ = true; tRollLeft_ = ms;
      break;
    case SubAction::Climb: fClimb_ = true; tClimb_ = ms; break;  // FUN_004bdf80 (num 9)
    case SubAction::Sink: fSink_ = true; tSink_ = ms; break;     // FUN_004be020 (num 7)
    default: break;  // once commands (bit 8) are handled in setAction
  }
}

// FUN_004624a9 (stick, DAT_0060f2c5): X < 0 FUN_004bf160 (yaw left), > 0 FUN_004bf1c0; Y < 0 FUN_004bf220 (nose
// down), > 0 FUN_004bf280 - the keyboard handlers' state with ms = |v| * 20 / 700 (max 20); any nonzero axis ->
// FUN_004c3ec0(1). FUN_00462689 (rudder, DAT_0060f2c9): < 0 FUN_004bf2e0 (roll left), > 0 FUN_004bf360 with
// |v| * 20 / 450 (max 20), only a nonzero rate acts and switches the autopilot off. FUN_00462749 (throttle,
// DAT_0060f2cd): target t >= 0 -> FUN_004bf3e0(t - thr) below it, FUN_004bf540(thr - t) above; t < 0 ->
// FUN_004bf4a0(thr - t) while thr > t.
void Submarine::joyTick() {
  if (joy.stick) {
    const int x = joy.x, y = joy.y;
    if (x < 0) heldHandler(SubAction::YawLeft, joy::stickRate(-x));
    else if (x > 0) heldHandler(SubAction::YawRight, joy::stickRate(x));
    if (y < 0) heldHandler(SubAction::NoseDown, joy::stickRate(-y));
    else if (y > 0) heldHandler(SubAction::NoseUp, joy::stickRate(y));
    if (x != 0 || y != 0) joyAutopilotOff();
  }
  if (joy.rudder && joy.r != 0 && steerOk()) {
    const int rate = joy::rudderRate(std::abs(joy.r));
    if (rate != 0) {
      heldHandler(joy.r < 0 ? SubAction::RollLeft : SubAction::RollRight, rate);
      joyAutopilotOff();
    }
  }
  if (joy.throttle != kNoThrottle) {
    const int t = joy.throttle;
    joy.throttle = kNoThrottle;
    if (t >= 0) {
      if (throttlePct_ < t) joyThrottleUp(t - throttlePct_);
      else if (throttlePct_ > t) joyThrottleDown(throttlePct_ - t);
    } else if (throttlePct_ > t) {
      joyReverse(throttlePct_ - t);
    }
  }
}

// FUN_004bf3e0 / FUN_004bf4a0: not destroyed (+0x190), no +0x290, not docking (DAT_006439c0), no +0x3E8 (steerBase),
// FUN_004c3f40 (autopilot off or not in phases 1..3), energy (+0x380), FUN_004bdca0 (silent running: message 118/125)
// FUN_004c3ec0(1) from a joystick handler: +0x30C / +0x310 at once (the world shows text 167 afterwards)
void Submarine::joyAutopilotOff() {
  if (autopilot) joyApOff = true;
  autopilot = false;
  apPhase = 0;
}

bool Submarine::joyThrottleOk() const {
  return steerBase && !(autopilot && apPhase >= 1 && apPhase <= 3);
}

void Submarine::joyThrottleUp(int n) {
  if (!joyThrottleOk() || !hasEnergy) return;
  if (silentRunning) { silentRefused = true; return; }
  if (!engines) engines = true;  // FUN_004be430
  throttlePct_ = std::min(100, throttlePct_ + n);
  if (n != 0 && !(!autopilot || apPhase == 4)) joyAutopilotOff();  // FUN_004c3f70
  quickStop_ = false;  // +0x268
}

void Submarine::joyReverse(int n) {
  if (!joyThrottleOk() || !hasEnergy) return;
  if (silentRunning) { silentRefused = true; return; }
  if (!engines) engines = true;
  throttlePct_ = std::max(-10, throttlePct_ - n);
  joyAutopilotOff();
  quickStop_ = false;
}

void Submarine::joyThrottleDown(int n) {  // FUN_004bf540: needs the engines on (+0x19C), no energy check
  if (!joyThrottleOk() || !engines) return;
  if (throttlePct_ > 0) throttlePct_ = std::max(0, throttlePct_ - n);
  if (n != 0 && (throttlePct_ == 0 || !(!autopilot || apPhase == 4))) joyAutopilotOff();
  quickStop_ = false;
}

void Submarine::update(float dt, const CollisionEnv& env) {
  apEnded = 0;
  tickLog.clear();
  frameInput(int(std::lround(dt * 1000.0f)));
  acc_ += dt;
  while (acc_ >= 0.02f) {
    tick(env);
    tickLog.push_back({tickContact_, speedI_});
    acc_ -= 0.02f;
  }
  syncFloats();
}

// FUN_004bca30: four vertical engines E0..E3 (+0x240..); front = E0+E1, rear = E2+E3, left = E0+E2,
// right = E1+E3. The block tests use the sums stored at the end of the previous tick (as the original).
void Submarine::engineModel() {
  int& e0 = eng_[0]; int& e1 = eng_[1]; int& e2 = eng_[2]; int& e3 = eng_[3];
  const int front = e0 + e1, rear = e2 + e3, left = e0 + e2, right = e1 + e3, total = front + rear;
  const double rpr = double(cls_.rollPitchRateI);  // Player+0x348
  const double* ef = efficiency;
  const double ePitch = std::min(0.5 * (ef[11] + ef[12]), 0.5 * (ef[13] + ef[14]));
  const double eRoll = std::min(0.5 * (ef[13] + ef[11]), 0.5 * (ef[14] + ef[12]));
  const double eVert = 0.25 * (ef[13] + ef[14] + ef[11] + ef[12]);
  auto eqPitch = [&] { const int a = (e2 + e0) >> 1; e2 = e0 = a; const int b = (e3 + e1) >> 1; e3 = e1 = b; };
  auto eqRoll = [&] { const int a = (e1 + e0) >> 1; e1 = e0 = a; const int b = (e3 + e2) >> 1; e3 = e2 = b; };
  auto all = [&](int d) { e0 += d; e1 += d; e2 += d; e3 += d; };

  if (fPitchDown_) {  // +0x2D4: front engines up, rear down -> nose down
    if (pitchI_ <= cls_.pitchMinI) tPitchDown_ = 0;
    if (!pitchKey_ && tPitchDown_ < 1) tPitchDown_ = 0;
    const int t = tPitchDown_;
    if (t > 0) {
      const int s = ftol(ePitch * rpr + 0.1);
      e0 += s; e1 += s; e2 -= s; e3 -= s;
      tPitchDown_ = t - 0x14;
    } else if (t == 0) {
      const int s = ftol(2 * ePitch * rpr + 0.1);
      if (s * 4 < front - rear) { e0 -= s; e1 -= s; e2 += s; e3 += s; }
      else { eqPitch(); fPitchDown_ = false; }
    }
  }
  if (fPitchUp_) {  // +0x2D8
    if (cls_.pitchMaxI <= pitchI_) tPitchUp_ = 0;
    if (!pitchKey_ && tPitchUp_ < 1) tPitchUp_ = 0;
    const int t = tPitchUp_;
    if (t > 0) {
      const int s = ftol(ePitch * rpr + 0.1);
      e0 -= s; e1 -= s; e2 += s; e3 += s;
      tPitchUp_ = t - 0x14;
    } else if (t == 0) {
      const int s = ftol(2 * ePitch * rpr + 0.1);
      if (s * 4 < rear - front) { e0 += s; e1 += s; e2 -= s; e3 -= s; }
      else { eqPitch(); fPitchUp_ = false; }
    }
  }
  if (fLevelPitch_) {  // +0x304
    if (pitchI_ < 0x80 && pitchI_ > -0x80) {
      eqPitch();
      fLevelPitch_ = false;
      pitchI_ = 0;
    } else {
      int v = ftol(ePitch * rpr * 5.0 + 0.1);
      if (pitchI_ > 0) v = -v;
      e0 -= v; e2 += v; e1 -= v; e3 += v;
    }
  }
  if (fRollRight_) {  // +0x2E0
    if (cls_.rollMaxI <= rollI_) tRollRight_ = 0;
    if (!rollKey_ && tRollRight_ < 1) tRollRight_ = 0;
    const int t = tRollRight_;
    if (t > 0) {
      const int s = ftol(eRoll * rpr + 0.1);
      e0 += s; e2 += s; e1 -= s; e3 -= s;
      tRollRight_ = t - 0x14;
    } else if (t == 0) {
      const int s = ftol(2 * eRoll * rpr + 0.1);
      if (s * 4 < left - right) { e0 -= s; e1 += s; e2 -= s; e3 += s; }
      else { eqRoll(); fRollRight_ = false; fLevelRoll_ = true; }  // roll returns to level (manual)
    }
  }
  if (fRollLeft_) {  // +0x2DC
    if (rollI_ <= cls_.rollMinI) tRollLeft_ = 0;
    if (!rollKey_ && tRollLeft_ < 1) tRollLeft_ = 0;
    const int t = tRollLeft_;
    if (t > 0) {
      const int s = ftol(eRoll * rpr + 0.1);
      e0 -= s; e2 -= s; e1 += s; e3 += s;
      tRollLeft_ = t - 0x14;
    } else if (t == 0) {
      const int s = ftol(2 * eRoll * rpr + 0.1);
      if (s * 4 < right - left) { e0 += s; e1 -= s; e2 += s; e3 -= s; }
      else { eqRoll(); fRollLeft_ = false; fLevelRoll_ = true; }
    }
  }
  if (fLevelRoll_) {  // +0x300
    if (rollI_ < 0x80 && rollI_ > -0x80) {
      eqRoll();
      fLevelRoll_ = false;
      rollI_ = 0;
    } else {
      int v = ftol(eRoll * rpr * 5.0 + 0.1);
      if (rollI_ < 0) v = -v;
      e0 -= v; e1 += v; e2 -= v; e3 += v;
    }
  }
  // +0x2E4 (climb with half range) has no caller in single player; +0x2E8 sink with half range (asm 0x4bd491):
  // held: while total/4 - neutral < neutral/2 all engines + ftol(E * rpr + 0.1), E = 1 (unit rate) or e; released:
  // back by ftol(4 * e * rpr + 0.1) until 4 * neutral - total >= 4s, then the rest (total - 4 * neutral) / 4
  if (fHalfSink_) {
    if (tHalfSink_ < 1) tHalfSink_ = 0;
    const int t = tHalfSink_;
    if (t != 0) {
      if (total / 4 - kNeutral < kNeutral / 2) {
        const double E = (halfSinkUnit_ || eVert <= 0.03125) ? 1.0 : eVert;
        all(ftol(E * rpr + 0.1));
      }
      tHalfSink_ = t - 0x14;
    } else {
      int s = ftol(eVert * rpr * 4.0 + 0.1);
      if (s * 4 <= kNeutral * 4 - total) { fHalfSink_ = false; s = (total - kNeutral * 4) / 4; }
      all(-s);
    }
  }
  if (fClimb_) {  // +0x2EC "Steigen" (num 9): engines down -> positive vertical speed
    if (tClimb_ < 1) tClimb_ = 0;
    const int t = tClimb_;
    if (t == 0) {
      int s = ftol(eVert * rpr * 8.0 + 0.1);
      const int d = kNeutral * 4 - total;
      if (d <= s * 4) { fClimb_ = false; s = d / 4; }
      all(s);
    } else {
      if (kNeutral - total / 4 < kNeutral) all(-ftol(2 * eVert * rpr + 0.1));
      tClimb_ = t - 0x14;
    }
  }
  if (fSink_) {  // +0x2F0 "Sinken" (num 7)
    if (tSink_ < 1) tSink_ = 0;
    const int t = tSink_;
    if (t == 0) {
      int s = ftol(eVert * rpr * 8.0 + 0.1);
      // Original quirk (asm 0x4bd8d4): snaps only once the engines are >= 4s *below* neutral, so releasing
      // "sink" briefly overshoots into climbing before settling.
      if (s * 4 <= kNeutral * 4 - total) { fSink_ = false; s = (total - kNeutral * 4) / 4; }
      all(-s);
    } else {
      if (total / 4 - kNeutral < kNeutral) all(ftol(2 * eVert * rpr + 0.1));
      tSink_ = t - 0x14;
    }
  }
  // integrate attitude from the engine differentials
  const int nFront = e0 + e1, nRear = e2 + e3, nLeft = e0 + e2, nRight = e1 + e3, nTotal = nFront + nRear;
  pitchI_ += (nRear - nFront) >> 8;
  if (pitchI_ < cls_.pitchMinI) pitchI_ = cls_.pitchMinI;
  else if (cls_.pitchMaxI < pitchI_) pitchI_ = cls_.pitchMaxI;
  rollI_ += (nLeft - nRight) >> 9;
  if (rollI_ < cls_.rollMinI) rollI_ = cls_.rollMinI;
  else if (cls_.rollMaxI < rollI_) rollI_ = cls_.rollMaxI;
  vSpeedI_ = ((kNeutral * 4 - nTotal) * cls_.maxVertSpeedI) / 512 / 50;  // +0x21C (C truncation like the asm)
  pitchKey_ = rollKey_ = false;  // +0x2F4/+0x2F8 cleared every tick
}

// FUN_004bda90
void Submarine::yawModel() {
  int target = 0;
  turning = yawActive_;  // asm 0x4bda99..0x4bdb4c: +0x1A8 = 1 in every branch with +0x2FC set, else 0
  if (yawActive_) {
    const int r = yawTimerR_;
    if (r > 0x14) {
      target = 0x100;
      yawTimerR_ = r - 0x14;
    } else {
      if (r >= 1) {
        target = (r << 8) / 0x14;
      } else {
        const int l = yawTimerL_;
        if (l > 0x14) {
          target = -0x100;
          yawTimerL_ = l - 0x14;
          goto ramp;  // keeps turning (label LAB_004bdb52)
        }
        if (l < 1) { target = 0; yawTimerL_ = 0; }
        else target = -((l << 8) / 0x14);
      }
      yawTimerR_ = 0;
      yawActive_ = false;
    }
  }
ramp:
  if (yawInput_ < target) yawInput_ += 8;
  else if (target < yawInput_) yawInput_ -= 8;
  if (yawInput_ != 0) {
    double k = 0.5 * (efficiency[3] + efficiency[4]);  // FUN_00415cf0
    if (k < 0.3) k = 0.3;
    int v;
    if (speedI_ < 1) v = ftol(yawInput_ * k + 0.1);
    else {
      const double f = efficiency[15];  // FUN_00415d40 (0 while Player+0x454 is set - not modelled)
      v = ftol((double(speedI_ / 2000) * f + k) * yawInput_ + 0.1);
    }
    yawI_ += cls_.yawRateI * (v >> 5) / 100;
  }
  if (yawI_ < 0) yawI_ += 0x1000;
  if (yawI_ > 0xfff) yawI_ -= 0x1000;
}

// FUN_004bc190 (max speeds +0x320 / +0x324)
void Submarine::maxSpeeds(int& vmax, int& vrev) const {
  maxSpeedsOf(cls_, relaxSpeed, 0.5 * (efficiency[1] + efficiency[2]), towLoad, afterburner, vmax, vrev);  // FUN_00415ca0
}

void Submarine::maxSpeedsOf(const ShipClass& c, double relaxSpeed, double eMain, int towLoad, bool afterburner,
                            int& vmax, int& vrev) {
  vmax = ftol(c.maxSpeedI * relaxSpeed * eMain + 0.1);         // +0x320
  vrev = ftol((c.maxSpeedI / 7) * relaxSpeed * eMain + 0.1);   // +0x324 (+0x32C = max/7)
  if (towLoad >= 0) {  // +0x394: the winch's damage (FUN_0040e890(0x1D, 0) +0x28 * 100 / vtable +0x1B0(1))
    vmax = (100 - towLoad) * vmax / 400;
    vrev = (100 - towLoad) * vrev / 400;
  }
  if (afterburner) {  // +0x40C: +0x320 / +0x324 * 1.5 (DAT_005933d0)
    vmax = ftol(vmax * 1.5);
    vrev = ftol(vrev * 1.5);
  }
}

double Submarine::throttleSpeed(int tt) const {  // FUN_004bc370 (cm/s at throttle tt, max +0x230 = 100)
  int vmax, vrev;
  maxSpeeds(vmax, vrev);
  return throttleSpeedOf(tt, vmax, vrev);
}

double Submarine::throttleSpeedOf(int tt, int vmax, int vrev) {
  const double f = double(tt) / (tt < 1 ? 10.0 : 100.0);
  if (f > 0.216) return std::pow(f, 1.0 / 3.0) * vmax;
  if (f >= 0.0) return f * vmax * 2.777777777777778;
  return f * vrev;
}

// FUN_004bc3f0/FUN_004bc490 (speed integration, values *1000)
double Submarine::speedStep(double v, int t) const {
  // FUN_004bc490: with the autopilot in phase 1..3 the throttle input is 0 (asm 0x4bc49d)
  if (autopilot && apPhase >= 1 && apPhase <= 3) t = 0;
  int vmax, vrev;
  maxSpeeds(vmax, vrev);
  return speedStepOf(v, t, vmax, vrev);
}

double Submarine::speedStepOf(double v, int t, int vmax, int vrev) {
  constexpr int kThrottleMax = 100;                                          // +0x230
  const double target = throttleSpeedOf(t, vmax, vrev) * 1000.0;
  double nv;
  if (std::fabs(v - target) < 3000.0) nv = target;
  else {
    const double V = vmax, F = V * V * V / kThrottleMax;
    double thrust = F * t;
    if ((t < 0 && v > 0) || (t > 0 && v < 0)) thrust *= 8.0;
    double d;
    if (v > V * 600.0) { const double c = v * 0.001; d = (thrust - c * c * c) * 1e-6; }
    else if (v >= 0) d = (thrust - V * V * v * 0.00036) * 1e-6;
    else d = vrev == 0 ? 1e-6 : (thrust - (F * 10.0 / vrev) * v * 0.001) * 1e-6;
    const double sum = v + d;
    if (d > 0) nv = target < sum ? target : (d < 3000.0 ? v + 3000.0 : sum);
    else if (d < 0) nv = sum < target ? target : (-d < 3000.0 ? v - 3000.0 : sum);
    else nv = v;
  }
  return nv;
}

void Submarine::speedModel() {
  const double nv = speedStep(speedMilli_, throttlePct_);
  speedMilli_ = nv;
  speedI_ = ftol(nv * 0.001 + (nv < 0 ? -0.4 : 0.4));
  if (quickStop_ && speedI_ < 1) {  // quick stop finished: everything off
    speedMilli_ = 0;
    quickStop_ = false;
    engines = false;
    speedI_ = 0;
    throttlePct_ = 0;
  }
}

void Submarine::axes(int side[3], int up[3], int fwd[3]) const { subAxes(yawI_, pitchI_, rollI_, side, up, fwd); }

void subAxesRad(float yaw, float pitch, float roll, int side[3], int up[3], int fwd[3]) {
  subAxes(int(std::lround(yaw / (2 * kPi) * 4096.0)) & 0xfff, int(std::lround(pitch / (kPi / 4) * 4096.0)),
          int(std::lround(roll / (kPi / 4) * 4096.0)), side, up, fwd);
}

int asin4096(int c) {
  const int a = c < 0 ? -c : c;
  const int t = a >= 1024 ? 1024 : int(std::asin(double(a) / 1024.0) * 4096.0 / 6.283185307179586);
  return c < 0 ? -t : t;
}

void anglesFromRows(const int side[3], const int fwd[3], int& a1, int& a2, int& a3) {
  a1 = asin4096(fwd[1]);
  a2 = asin4096(side[1]);
  int h[3] = {fwd[0], 0, fwd[2]};
  fx::norm1024(h);  // FUN_00553290(10)
  a3 = asin4096(h[0]);
  if (h[2] < 0) a3 = 0x800 - a3;
  if (a3 < 0) a3 += 0x1000;
}

void subAxes(int yawI_, int pitchI_, int rollI_, int side[3], int up[3], int fwd[3]) {
  side[0] = 0x400; side[1] = 0; side[2] = 0;
  up[0] = 0; up[1] = 0x400; up[2] = 0;
  fwd[0] = 0; fwd[1] = 0; fwd[2] = 0x400;
  {  // FUN_0051e920: forward = up * sin + forward * cos, normalised; up = n(forward x side)
    const int a = pitchI_ >> 3, sn = fx::sin4096(a), cs = fx::cos4096(a);
    for (int k = 0; k < 3; ++k) fwd[k] = up[k] * sn + cs * fwd[k];
    fx::norm1024(fwd);
    fx::cross1024(fwd, side, up);
  }
  {  // FUN_0051e9c0: up = side * sin + up * cos, normalised; side = n(up x forward)
    const int a = rollI_ >> 3, sn = fx::sin4096(a), cs = fx::cos4096(a);
    for (int k = 0; k < 3; ++k) up[k] = side[k] * sn + cs * up[k];
    fx::norm1024(up);
    fx::cross1024(up, fwd, side);
  }
  {  // FUN_0051ea60: forward and side turned in x / z (>> 10), normalised; up = n(forward x side), forward = n(side x up)
    const int sn = fx::sin4096(yawI_), cs = fx::cos4096(yawI_);
    int x = fwd[0];
    fwd[0] = (fwd[2] * sn + x * cs) >> 10;
    fwd[2] = (fwd[2] * cs - x * sn) >> 10;
    fx::norm1024(fwd);
    x = side[0];
    side[0] = (side[2] * sn + x * cs) >> 10;
    side[2] = (side[2] * cs - x * sn) >> 10;
    fx::norm1024(side);
    fx::cross1024(fwd, side, up);
    fx::cross1024(side, up, fwd);
  }
}

void Submarine::frame(double r[3], double u[3], double f[3]) const {
  for (int k = 0; k < 3; ++k) { r[k] = mSide_[k] / 1024.0; u[k] = mUp_[k] / 1024.0; f[k] = mFwd_[k] / 1024.0; }
}

bool Submarine::insideBox(const Vec3& p) const {
  double r[3], u[3], f[3];
  frame(r, u, f);
  return torpedo_sim::insideBox(box_, pos, r, u, f, p);  // shared with the server
}

int Submarine::hitFace(const Vec3& other, const Vec3& otherDir, int radius) const {
  double r[3], u[3], f[3];
  frame(r, u, f);
  return torpedo_sim::hitFace(box_, pos, r, u, f, other, otherDir, radius);  // shared with the server
}

namespace {
// FUN_004b15a0: clips the segment p -> q against the box (b = +0x10 maxX, +0x14 minX, +0x18 maxY, +0x1C minY, +0x20
// maxZ, +0x24 minZ) plane by plane (y min, y max, x min, x max, z min, z max) and returns the first crossing found
bool segmentBox(const int b[6], const int p0[3], const int q0[3], int e[3]) {
  int px = p0[0], py = p0[1], pz = p0[2], qx = q0[0], qy = q0[1], qz = q0[2];
  auto clipY = [&](int Y, bool lower, int& ret) {  // ret: 0 miss, 1 hit (e set), 2 go on
    const int c = lower ? (Y < py) + 2 * (Y < qy) : (py < Y) + 2 * (qy < Y);
    if (c == 0) return ret = 0, void();
    if (c != 3) {
      const int ix = (qx - px) * (Y - py) / (qy - py) + px, iz = (qz - pz) * (Y - py) / (qy - py) + pz;
      if (ix <= b[0] && b[1] <= ix && iz <= b[4] && b[5] <= iz) { e[0] = ix; e[1] = Y; e[2] = iz; return ret = 1, void(); }
      if (c == 2) { px = ix; py = Y; pz = iz; } else { qx = ix; qy = Y; qz = iz; }
    }
    ret = 2;
  };
  auto clipX = [&](int X, bool lower, int& ret) {
    const int c = lower ? (X < px) + 2 * (X < qx) : (px < X) + 2 * (qx < X);
    if (c == 0) return ret = 0, void();
    if (c != 3) {
      const int iz = (qz - pz) * (X - px) / (qx - px) + pz, iy = (qy - py) * (X - px) / (qx - px) + py;
      if (iz < b[4] && b[5] < iz) { e[0] = X; e[1] = iy; e[2] = iz; return ret = 1, void(); }
      if (c == 2) { px = X; py = iy; pz = iz; } else { qx = X; qy = iy; qz = iz; }
    }
    ret = 2;
  };
  int r = 0;
  clipY(b[3], true, r);  if (r != 2) return r == 1;
  clipY(b[2], false, r); if (r != 2) return r == 1;
  clipX(b[1], true, r);  if (r != 2) return r == 1;
  clipX(b[0], false, r); if (r != 2) return r == 1;
  for (int k = 0; k < 2; ++k) {  // z min (+0x24), z max (+0x20): the first crossing is taken without a further test
    const int Z = k == 0 ? b[5] : b[4];
    const int c = k == 0 ? (Z < pz) + 2 * (Z < qz) : (pz < Z) + 2 * (qz < Z);
    if (c == 0) return false;
    if (c != 3) {
      e[0] = (qx - px) * (Z - pz) / (qz - pz) + px;
      e[1] = (qy - py) * (Z - pz) / (qz - pz) + py;
      e[2] = Z;
      return true;
    }
  }
  e[0] = px; e[1] = py; e[2] = pz;
  return true;
}
}  // namespace

bool Submarine::clipSegment(const int box[6], const int p[3], const int q[3], int e[3]) { return segmentBox(box, p, q, e); }

int Submarine::boxGap(const int box[6], const int p[3]) {
  if (p[0] >= box[1] && p[0] <= box[0] && p[1] >= box[3] && p[1] <= box[2] && p[2] >= box[5] && p[2] <= box[4])
    return 0;  // FUN_004b1550
  const int q[3] = {0, 0, 0};
  int e[3];
  if (!segmentBox(box, p, q, e)) return -1;  // FUN_004b15a0
  return fx::length3(p[0] - e[0], p[1] - e[1], p[2] - e[2]);
}

int Submarine::mineGap(const Vec3& m) const {
  const int d[3] = {int(m.x) - int(pos.x), int(m.y) - int(pos.y), int(m.z) - int(pos.z)};
  auto dot = [&](const int* row) { return (row[0] * d[0] + row[1] * d[1] + row[2] * d[2]) >> 10; };
  const int p[3] = {dot(mSide_), dot(mUp_), dot(mFwd_)};
  return boxGap(box_, p);
}

void Submarine::setBox(int maxX, int minX, int maxY, int minY, int maxZ, int minZ) {
  box_[0] = maxX; box_[1] = minX; box_[2] = maxY; box_[3] = minY; box_[4] = maxZ; box_[5] = minZ;
  uint64_t sq = 0;
  for (int v : box_) sq += uint64_t(int64_t(v) * v);
  pushDiv_ = std::max(1, int(fx::sqrt64(sq)) / 400);  // FUN_004b5bf0 0x4b5ddc..0x4b5e44 (guard: own, avoids / 0)
}

// Player vtable +0x18 = FUN_004b1240: both end points into object coordinates (rows +0x98 / +0x8C / +0x80, >> 10),
// then FUN_004b15a0 clips the segment against the model box (the player has no box list +0xD0)
bool Submarine::segmentHitsBox(const Vec3& a, const Vec3& b) const {
  auto local = [&](const Vec3& p, float out[3]) {
    const int d[3] = {int(p.x) - int(pos.x), int(p.y) - int(pos.y), int(p.z) - int(pos.z)};
    const int* rows[3] = {mSide_, mUp_, mFwd_};
    // 32-bit products wrap like the original's imul (unsigned arithmetic: no undefined behaviour far away)
    for (int k = 0; k < 3; ++k)
      out[k] = float(int32_t(uint32_t(rows[k][0]) * uint32_t(d[0]) + uint32_t(rows[k][1]) * uint32_t(d[1]) +
                             uint32_t(rows[k][2]) * uint32_t(d[2])) >> 10);
  };
  float p0[3], p1[3];
  local(a, p0);
  local(b, p1);
  const float lo[3] = {float(box_[1]), float(box_[3]), float(box_[5])}, hi[3] = {float(box_[0]), float(box_[2]), float(box_[4])};
  float t0 = 0, t1 = 1;
  for (int k = 0; k < 3; ++k) {  // slab test (**approximation** of the outcode clipper FUN_004b15a0, same result)
    const float d = p1[k] - p0[k];
    if (std::abs(d) < 1e-6f) {
      if (p0[k] < lo[k] || p0[k] > hi[k]) return false;
      continue;
    }
    float ta = (lo[k] - p0[k]) / d, tb = (hi[k] - p0[k]) / d;
    if (ta > tb) std::swap(ta, tb);
    t0 = std::max(t0, ta);
    t1 = std::min(t1, tb);
    if (t0 > t1) return false;
  }
  return true;
}

void Submarine::testPoints(Vec3 out[10], int lower) const {
  double r[3], u[3], f[3];  // rows +0x98 / +0x8C / +0x80 (axes)
  frame(r, u, f);
  auto at = [&](int sx, int uy, int fz) {
    return Vec3{float(pos.x + r[0] * sx + u[0] * uy + f[0] * fz), float(pos.y + r[1] * sx + u[1] * uy + f[1] * fz),
                float(pos.z + r[2] * sx + u[2] * uy + f[2] * fz)};
  };
  // FUN_0054a240 (asm 0x54a30a..0x54af73): axis +0x98 outer (+0xBC, +0xB8), axis +0x8C (+0xC4, +0xC0), forward
  // axis +0x80 inner (+0xCC back, +0xC8 front) -> even points = back corners (damage / 50), odd = front (/ 200)
  int n = 0;
  for (int sx : {box_[1], box_[0]})
    for (int uy : {box_[3] - lower, box_[2]})
      for (int fz : {box_[5], box_[4]})
        out[n++] = at(sx, uy, fz);
  out[8] = at(0, 0, box_[4]);              // nose (pos + fwd * [+0xC8])
  out[9] = pos;                            // centre
}

int Submarine::groundGap(const CollisionEnv& env) const {
  if (!env.ground) return -1000000;
  Vec3 pt[10];
  testPoints(pt);
  int g = int(env.ground(pt[0].x, pt[0].z)) + 1 - int(pt[0].y);
  for (int k = 1; k < 10; ++k) g = std::max(g, int(env.ground(pt[k].x, pt[k].z)) + 1 - int(pt[k].y));
  return g;
}

void Submarine::tick(const CollisionEnv& env) {
  speedModel();   // FUN_004b66a0 calls FUN_004bc190/FUN_004bc3f0 first
  // FUN_004b66a0 0x4b694c..: dormant state 0 with vertical efficiency 1/4 * (e11..e14) <= 1/32 -> sink with half
  // range (+0x2E8 = 1, +0x2C8 = 20); state 1 sinks the same way with the engines off (0x4b69b7..)
  const double ev = 0.25 * (efficiency[13] + efficiency[14] + efficiency[11] + efficiency[12]);
  if (dormantState == 0 && ev <= 0.03125) holdHalfSink(true);
  if (dormantState == 1) { engines = false; holdHalfSink(true); }
  // 0x4b7205..: no energy (+0x380 == 0): engines off unless silent running +0x270 (FUN_004be4e0(0)), level pitch and roll
  // (+0x300 / +0x304), sink with half range while vtable +0x3C < -300, else dormant state 1 -> 2 (message 200 and
  // autopilot off: World)
  noEnergyTick = !hasEnergy;
  if (!hasEnergy) {
    if (!silentRunning) engines = false;
    fLevelPitch_ = fLevelRoll_ = true;
    if (groundGap(env) < -300) holdHalfSink(true);
    else if (dormantState == 1) dormantGround = true;
  }
  // FUN_004b66a0 0x4b70f8: the autopilot FUN_004c0fb0; in its phases 3..5 the matrix keeps the heading it set, in
  // phases 3..6 the vertical engines (FUN_004bca30) and the yaw model (FUN_004bda90) are skipped (+0x21C stays as set)
  if (autopilot && env.autopilot) autopilotTick(*env.autopilot, env);
  const bool apSteering = autopilot && apPhase >= 3;
  // the matrix is rebuilt from the angles of the tick start (before FUN_004bca30 / FUN_004bda90, asm order in
  // FUN_004b66a0); its forward row +0x80 drives the velocity
  if (!(apSteering && apPhase <= 5)) updateMatrix();
  joyTick();  // 0x4b7185: always, also in the autopilot phases 3..5 (0x4b710e jumps there)
  if (!apSteering) {
    engineModel();
    yawModel();
  }
  syncFloats();
  // FUN_004b66a0: vel = (dir*1024 * speed) >> 10, vel.y += vertical speed, pos += vel * 20 / 1000 (integers).
  const int dx = mFwd_[0], dy = mFwd_[1], dz = mFwd_[2];
  velI_[0] = (dx * speedI_) >> 10;
  velI_[1] = ((dy * speedI_) >> 10) + vSpeedI_;
  velI_[2] = (dz * speedI_) >> 10;
  pos.x += float(velI_[0] * 20 / 1000);
  pos.y += float(velI_[1] * 20 / 1000);
  pos.z += float(velI_[2] * 20 / 1000);

  bool contact = false;  // iStack_31c in FUN_004b66a0
  // ---- terrain (Player vtable +0x38 = FUN_004b92c0): lift so that every test point is >= 1 above ground
  groundContact = false;
  if (env.ground) {
    Vec3 pt[10];
    testPoints(pt);
    int lift = 0;
    for (const Vec3& q : pt) {
      const int h = int(env.ground(q.x, q.z)), y = int(q.y);
      if (lift <= h - y) lift = h + 1 - y;
    }
    if (lift != 0) {
      pos.y += float(lift);
      groundContact = true;
      // 0x4b74a9: lifted by the terrain in phase 6 -> FUN_004c3f20(2) (target reached)
      if (autopilot && apPhase == 6) { autopilot = false; apPhase = 0; apEnded = 2; }
      if (dormantState == 1) dormantGround = true;  // FUN_004b66a0: lift (vtable +0x38) -> DAT_00643be4 1 -> 2
      const double ev = 0.25 * (efficiency[13] + efficiency[14] + efficiency[11] + efficiency[12]);
      // FUN_004b66a0 (0x4b7...): only with energy (+0x380 != 0) and without autopilot (+0x30C == 0)
      if (hasEnergy && !autopilot && ev > 0.03125) contact = true;
    }
  }
  // ---- static objects (FUN_0054a240): first test point inside an object -> back to the old position, stop
  blocked = false;
  if (env.solid) {
    Vec3 pt[11];
    testPoints(pt, towHooked ? 400 : 0);  // FUN_0054a240: +0x394 / +0x398 -> +0xC4 - 400
    int npt = 10;
    if (dockDevice) {  // FUN_0054a240: with +0x28C an 11th point pos + forward * DockingCoord.z (class +0xE0)
      double r[3], u[3], f[3];
      frame(r, u, f);
      const double dz = double(cls_.dockingReach) - 800.0;
      pt[10] = {float(pos.x + f[0] * dz), float(pos.y + f[1] * dz), float(pos.z + f[2] * dz)};
      npt = 11;
    }
    for (int kk = 0; kk < npt; ++kk) {
      // FUN_0054a240 0x54b1f6..0x54b2c7: a point outside the objects -> for a main refinery in the cell list of the
      // point's cell (A192: the cells of its square +- radius) the pillar test FUN_00512ed0 (player vtable
      // +0x18 against the four pillar segments); a hit counts as point 9 and sets DAT_006438bc
      const RefineryPillars* pillarHit = nullptr;
      if (!env.solid(pt[kk])) {
        for (const RefineryPillars& rp : env.refineries) {
          if (!rp.holds(pt[kk])) continue;
          for (int i = 0; i < 4 && !pillarHit; ++i)
            if (segmentHitsBox(rp.top[i], rp.bottom[i])) pillarHit = &rp;
          if (pillarHit) break;
        }
        if (!pillarHit) continue;
      }
      const int k = pillarHit ? 9 : kk == 10 ? 8 : kk;  // DAT_006449e0: point 10 counts as the nose (8)
      // FUN_004b66a0 0x4b74f2: the impact is the speed +0x154 (EBX); only for a mover as the hit object (a foreign
      // SARAC) the relative speed of both (moverHit, dealt by the caller)
      const bool mover = !pillarHit && env.moverHit && env.moverHit(k, speedI_);
      const int impact = speedI_;
      // FUN_004bf6b0(impact, mode): even points (back corners) -> mode 2 (/50), others -> mode 1 (/200)
      const bool even = k < 8 && (k % 2) == 0;
      const int a = impact - 0x2ee;
      const int dmg = mover || a < 0 ? 0 : (even ? a / 0x32 : a / 200);
      if (dmg > 0) { hits.push_back({dmg, even ? 2 : 1, false, k}); damageTotal += dmg; }
      // FUN_004b66a0 0x4b7b08..0x4b8e1d (switch on the point index): the position is NOT reset - the centre is pushed
      // away from the hit point: pos -= ((offset of the point) / +0x228 / 2) >> 10, offset = side * x + up * y + fwd
      // * z with the point's own box values (rows x 1024); points 8 and 9 both use fwd * maxZ + up * maxY
      // (0x4b8c6c). Only an index > 9 restores the old position (0x4b8e1f, not reachable here).
      if (pillarHit) {
        // asm 0x4b8de0..0x4b8e1d (hit object MAIN_REFINERY and DAT_006438bc): instead of the box push x / z +=
        // FUN_005536d0(7)(SARAC - refinery) = (d << 7) / |d| (Math_Length2D, Math_ShlDiv) - 128 units away
        int dx = int(pos.x) - int(pillarHit->cx), dz = int(pos.z) - int(pillarHit->cz);
        if (const int len = fx::length2(dx, dz); len != 0) {
          dx = int((int64_t(dx) << 7) / len);
          dz = int((int64_t(dz) << 7) / len);
        }
        pos.x = float(int(pos.x) + dx);
        pos.z = float(int(pos.z) + dz);
      } else {
        const bool centre = k >= 8;
        const int sx = centre ? 0 : (k & 4 ? box_[0] : box_[1]);
        const int uy = centre ? box_[2] : (k & 2 ? box_[2] : box_[3]);
        const int fz = centre ? box_[4] : (k & 1 ? box_[4] : box_[5]);
        int push[3];
        for (int a = 0; a < 3; ++a) {
          const int v = mSide_[a] * sx + mUp_[a] * uy + mFwd_[a] * fz;
          push[a] = ((v / pushDiv_) / 2) >> 10;
        }
        pos.x = float(int(pos.x) - push[0]);
        pos.y = float(int(pos.y) - push[1]);
        pos.z = float(int(pos.z) - push[2]);
      }
      speedI_ = 0;            // +0x154; FUN_004b66a0 also clears +0x238/+0x23C (in_ECX[0x8e/0x8f]); throttle stays
      speedMilli_ = 0;
      velI_[0] = velI_[1] = velI_[2] = 0;
      contact = true;
      blocked = true;
      break;
    }
  }
  tickContact_ = contact;  // iStack_31c: FUN_004bbd50(contact) at the end of the tick (0x4b924d)
  // ---- FUN_004bf700: ground impact damage (|vel . terrain normal| - 750) / 200, at most once per second
  if (groundDamageCooldown_ > 0) groundDamageCooldown_ -= 0x14;
  else if (contact && env.ground) {
    float nx, ny, nz;
    if (env.groundNormal) {  // FUN_0054a040: normal of the terrain triangle under the SARAC
      const Vec3 n = env.groundNormal(pos.x, pos.z);
      nx = n.x; ny = n.y; nz = n.z;
    } else {
      const float d = 200.0f;
      nx = env.ground(pos.x - d, pos.z) - env.ground(pos.x + d, pos.z);
      nz = env.ground(pos.x, pos.z - d) - env.ground(pos.x, pos.z + d);
      ny = 2 * d;
    }
    const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
    int vn = int((velI_[0] * nx + velI_[1] * ny + velI_[2] * nz) / nl);
    if (vn < 0) vn = -vn;
    const int dmg = (vn - 0x2ee) / 200;
    if (dmg > 0) {
      hits.push_back({dmg, 4, true});
      damageTotal += dmg;
      groundDamageCooldown_ = 1000;
    }
  }
}

void Submarine::syncFloats() {
  yaw = float(yawI_ / 4096.0 * 2 * kPi);
  pitch = float(pitchI_ / 4096.0 * (kPi / 4));
  roll = float(rollI_ / 4096.0 * (kPi / 4));
  throttle = throttlePct_ / 100.0f;
  speed = float(speedI_);
  vertSpeed = float(vSpeedI_);
}

// ---- autopilot (FUN_004c0fb0, Player +0x308..+0x31C) ------------------------------------------------------------

int Submarine::brakeDistance() const {  // FUN_004bc6a0
  double v = speedMilli_, acc = 0;
  int s = speedI_;
  while (s != 0) {
    v = speedStep(v, 0);
    acc += s * 0.02;
    s = ftol(v * 0.001 + (v < 0 ? -0.4 : 0.4));
  }
  return ftol(acc);
}

int Submarine::timeToCover(int dist, int t) const {  // FUN_004bc7e0
  double v = speedMilli_;
  int s = speedI_, ms = 0, d = 0;
  bool first = true;
  while ((s != 0 || first) && d < dist) {
    first = false;
    v = speedStep(v, t);
    ms += 20;
    s = ftol(v * 0.001 + (v < 0 ? -0.4 : 0.4));
    d = ftol(s * 20 * 0.001 + d);
  }
  return ms;
}

int Submarine::climbRate() const {  // FUN_004bc8c0: +0x330 * (1/4 (e13 + e14 + e11 + e12) + 1) / 2, at least 50
  const double e = (efficiency[13] + efficiency[14] + efficiency[11] + efficiency[12]) * 0.25;
  return std::max(50, ftol(double(cls_.maxVertSpeedI) * ((e + 1.0) * 0.5)));
}

int Submarine::sinkRate() const {  // FUN_004bc940: half of it, at least 50
  const double e = (efficiency[13] + efficiency[14] + efficiency[11] + efficiency[12]) * 0.25;
  return std::max(50, ftol(double(cls_.maxVertSpeedI) * ((e + 1.0) * 0.5) * 0.5));
}

namespace {
// FUN_004c47c0 / FUN_004c4840 / FUN_004c4900: a difference wrapped into [-size/2, size/2]
int wrapDiff(int d, int size) {
  if (size <= 0) return d;
  if (size / 2 < d) return d - size;
  if (d < -(size / 2)) return d + size;
  return d;
}
void norm2(int v[2]) {  // FUN_005536d0(10)
  const int l = fx::length2(v[0], v[1]);
  if (l != 0) { v[0] = fx::shiftDiv(v[0], 10, l); v[1] = fx::shiftDiv(v[1], 10, l); }
}
int acos4096(int c) {  // FUN_004c59c0 = 0x400 - FUN_004c59a0 (arcsine table 0x5C8308, trunc(asin * 4096 / 2pi), odd)
  const int a = c < 0 ? -c : c;
  const int t = a >= 1024 ? 1024 : int(std::asin(double(a) / 1024.0) * 4096.0 / 6.283185307179586);
  return 0x400 - (c < 0 ? -t : t);
}
// the segment a -> b (object coordinates) against the box lo..hi: entry parameter 0..1, or -1 (FUN_004b15a0)
double segBox(const double a[3], const double b[3], const double lo[3], const double hi[3]) {
  double t0 = 0, t1 = 1;
  for (int k = 0; k < 3; ++k) {
    const double d = b[k] - a[k];
    if (std::fabs(d) < 1e-9) {
      if (a[k] < lo[k] || a[k] > hi[k]) return -1;
      continue;
    }
    double ta = (lo[k] - a[k]) / d, tb = (hi[k] - a[k]) / d;
    if (ta > tb) std::swap(ta, tb);
    t0 = std::max(t0, ta);
    t1 = std::min(t1, tb);
    if (t0 > t1) return -1;
  }
  return t0;
}
// a world difference into the object's frame (rows +0x98 / +0x8C / +0x80, >> 10)
void toObject(const ApObstacle& o, const int d[3], double out[3]) {
  out[0] = double((o.side[0] * d[0] + o.side[1] * d[1] + o.side[2] * d[2]) >> 10);
  out[1] = double((o.up[0] * d[0] + o.up[1] * d[1] + o.up[2] * d[2]) >> 10);
  out[2] = double((o.fwd[0] * d[0] + o.fwd[1] * d[1] + o.fwd[2] * d[2]) >> 10);
}
}  // namespace

void Submarine::apObstacles(const AutopilotEnv& ap, std::vector<ApObstacle>& out) const {
  // FUN_0054b580: none while the SARAC is above the sea level or in the ground (TERRAIN2 vtable +0x68 =
  // FUN_00549b90); three rays of 15000 cm along the horizontal heading from the rear corners and the rear centre
  // (pos + (fwd * minZ + side * minX / maxX) >> 10, pos + (fwd * minZ) >> 10); an object counts when a ray at the
  // object's height (+0x78) crosses its box (FUN_004b15a0 with ECX = object +0xA8)
  out.clear();
  const int px = int(std::lround(pos.x)), py = int(std::lround(pos.y)), pz = int(std::lround(pos.z));
  if (ap.seaLevel < py || (ap.ground && py <= ap.ground(px, pz))) return;
  std::vector<ApObstacle> all;
  if (ap.obstacles) ap.obstacles(all);
  int n[2] = {mFwd_[0], mFwd_[2]};
  norm2(n);
  const int minZ = box_[5], minX = box_[1], maxX = box_[0];
  int start[3][2];
  const int sides[3] = {minX, maxX, 0};
  for (int r = 0; r < 3; ++r) {
    const int ox = (mFwd_[0] * minZ + mSide_[0] * sides[r]) >> 10, oz = (mFwd_[2] * minZ + mSide_[2] * sides[r]) >> 10;
    start[r][0] = px + ox;
    start[r][1] = pz + oz;
  }
  const int ex = (n[0] * 15000) >> 10, ez = (n[1] * 15000) >> 10;
  for (const ApObstacle& o : all) {
    const double lo[3] = {double(o.box[1]), double(o.box[3]), double(o.box[5])};
    const double hi[3] = {double(o.box[0]), double(o.box[2]), double(o.box[4])};
    for (int r = 0; r < 3; ++r) {
      const int a[3] = {wrapDiff(start[r][0] - o.pos[0], ap.worldW), 0, wrapDiff(start[r][1] - o.pos[2], ap.worldD)};
      const int b[3] = {a[0] + ex, 0, a[2] + ez};
      double la[3], lb[3];
      toObject(o, a, la);
      toObject(o, b, lb);
      if (segBox(la, lb, lo, hi) >= 0) { out.push_back(o); break; }
    }
  }
}

int Submarine::apDistance(const ApObstacle& o, const AutopilotEnv& ap) const {
  // FUN_004c2830: rays of 15000 cm along the horizontal heading from pos + side * minX, pos + side * maxX and pos, at
  // the object's height, against its box grown by the own radius (+0x18); a start inside -> 0; else the smallest
  // distance to the entry point (FUN_00575e72), 0 without a hit
  const int px = int(std::lround(pos.x)), pz = int(std::lround(pos.z));
  int n[2] = {mFwd_[0], mFwd_[2]};
  norm2(n);
  const int r = radius_;
  const double lo[3] = {double(o.box[1] - r), double(o.box[3] - r), double(o.box[5] - r)};
  const double hi[3] = {double(o.box[0] + r), double(o.box[2] + r), double(o.box[4] + r)};
  const int ex = (n[0] * 15000) >> 10, ez = (n[1] * 15000) >> 10;
  const int sides[3] = {box_[1], box_[0], 0};
  int best = 0;
  bool any = false;
  for (int k = 0; k < 3; ++k) {
    const int sx = px + ((mSide_[0] * sides[k]) >> 10), sz = pz + ((mSide_[2] * sides[k]) >> 10);
    const int a[3] = {wrapDiff(sx - o.pos[0], ap.worldW), 0, wrapDiff(sz - o.pos[2], ap.worldD)};
    const int b[3] = {a[0] + ex, 0, a[2] + ez};
    double la[3], lb[3];
    toObject(o, a, la);
    toObject(o, b, lb);
    if (la[0] >= lo[0] && la[0] <= hi[0] && la[1] >= lo[1] && la[1] <= hi[1] && la[2] >= lo[2] && la[2] <= hi[2])
      return 0;  // FUN_004b1550
    const double t = segBox(la, lb, lo, hi);
    if (t < 0) continue;
    const double h[3] = {la[0] + (lb[0] - la[0]) * t, la[1] + (lb[1] - la[1]) * t, la[2] + (lb[2] - la[2]) * t};
    const int d = fx::length3(int(h[0] - la[0]), int(h[1] - la[1]), int(h[2] - la[2]));
    if (!any || d < best) best = d;
    any = true;
  }
  return best;
}

bool Submarine::apSteer(int dx, int dz) {
  // FUN_004c0fb0 phases 3 / 4: n = FUN_005536d0(10)(target - pos); c = (n . heading) >> 10 clamped to +-1024; aligned
  // when |acos(c)| <= 0x32; else heading' = n2(perp * sin(3) + heading * cos(3)) with perp = (hz, -hx) or (-hz, hx)
  // (sign of hz * nx - nz * hx), +0x84 = 0, side = n(up x heading) (FUN_00553370), +0x174 = acos(hz), negative for hx < 0
  int n[2] = {dx, dz};
  norm2(n);
  const int hx = mFwd_[0], hz = mFwd_[2];
  int c = n[1] * hz + n[0] * hx;
  c = (c + ((c >> 31) & 0x3FF)) >> 10;
  if (std::abs(c) > 0x400) c = c >= 0 ? 0x400 : -0x400;
  if (std::abs(acos4096(c)) <= 0x32) return true;
  int perp[2];
  if (hz * n[0] - n[1] * hx < 0) { perp[0] = -hz; perp[1] = hx; }
  else { perp[0] = hz; perp[1] = -hx; }
  const int sn = fx::sin4096(3), cs = fx::cos4096(3);
  int v[2] = {perp[0] * sn + cs * hx, perp[1] * sn + cs * hz};
  norm2(v);
  mFwd_[0] = v[0];
  mFwd_[1] = 0;
  mFwd_[2] = v[1];
  fx::cross1024(mUp_, mFwd_, mSide_);
  yawI_ = acos4096(v[1]);
  if (-v[0] * 1024 > 0) yawI_ = -yawI_;
  return false;
}

void Submarine::autopilotTick(const AutopilotEnv& ap, const CollisionEnv& env) {
  (void)env;
  const int px = int(std::lround(pos.x)), py = int(std::lround(pos.y)), pz = int(std::lround(pos.z));
  // FUN_004c47c0: the target moved by the world size to the copy nearest to the SARAC
  const int tdx = wrapDiff(ap.target[0] - px, ap.worldW), tdz = wrapDiff(ap.target[2] - pz, ap.worldD);
  const int ty = ap.target[1];
  const int dist = fx::length2(tdx, tdz);  // FUN_00576028
  auto obstacleTop = [&](const ApObstacle& o) {  // top corners (+0xB8/+0xBC, +0xC0, +0xC8/+0xCC) in world y
    int top = INT32_MIN;
    for (const int x : {o.box[0], o.box[1]})
      for (const int z : {o.box[4], o.box[5]})
        top = std::max(top, (x * o.side[1] + o.box[2] * o.up[1] + z * o.fwd[1]) >> 10);
    return o.pos[1] - box_[3] + 300 + top;  // object y - own +0xC4 + 300 + highest corner
  };
  switch (apPhase) {
    case 1:  // FUN_004bde40 (controls usable: level pitch and roll), FUN_004be430 (engines on), throttle 0
      if (hasEnergy) fLevelPitch_ = fLevelRoll_ = true;
      engines = true;
      throttlePct_ = 0;
      apPhase = 2;
      return;
    case 2:  // standing and level: near (< 15001) and within the braking distance + 1000 -> 5, else turn
      if (speedI_ == 0 && pitchI_ == 0 && rollI_ == 0)
        apPhase = dist < 0x3A99 && dist <= brakeDistance() + 1000 ? 5 : 3;
      return;
    case 3:
      if (apSteer(tdx, tdz)) {
        apPhase = 4;
        throttlePct_ = 100;  // +0x230
      }
      yawActive_ = true;  // +0x2FC
      fLevelRoll_ = fLevelPitch_ = false;
      return;
    case 4: {
      vSpeedI_ = 0;
      if (dist < 0x3A99 && dist < brakeDistance() + 500) {
        apPhase = 5;
        throttlePct_ = 0;
        return;
      }
      apSteer(tdx, tdz);
      fLevelRoll_ = fLevelPitch_ = false;
      bool hold = false, climbing = false;
      std::vector<ApObstacle> obs;
      apObstacles(ap, obs);
      for (const ApObstacle& o : obs) {
        const int top = obstacleTop(o);
        if (py >= top + 500) continue;
        const int d = apDistance(o, ap);
        if (top <= py) {  // above it: keep the height while it lies before the target
          if (d < dist) hold = true;
          continue;
        }
        if (d < 0x1F5) {  // right in front: stop and climb
          speedMilli_ = 0;
          speedI_ = 0;
          climbing = true;
          vSpeedI_ = climbRate();
          continue;
        }
        if (d < dist) {  // climb when the height cannot be gained in the time to the object - 3 s
          const int t = timeToCover(d - 500, throttlePct_);
          const int t2 = t < 0xBB9 ? 0 : t - 3000;
          const int h = int(unsigned(climbRate()) * unsigned(t2) / 1000u);  // FUN_004bc9c0(t2, 1)
          climbing = true;
          if (top - py > h) vSpeedI_ = climbRate();
        }
      }
      if (climbing) return;
      // travel height: the target's height above its ground (+0x318 - ground) against the own height above ground
      // (+0x218), depth (+0x214) between 6000 and 387000
      const int want = ty - (ap.ground ? ap.ground(ap.target[0], ap.target[2]) : 0);
      const int depth = std::max(500, ap.seaLevel - py + 30000);
      const int above = py - (ap.ground ? ap.ground(px, pz) : 0);
      if (depth < 6000) {
        if (!hold) vSpeedI_ = -sinkRate();
      } else if (depth > 0x5E7B8) {
        vSpeedI_ = sinkRate();
      } else if (above > want + 500) {
        if (!hold && depth < 0x5DFE8) vSpeedI_ = -sinkRate();
      } else if (above < want - 500 && depth > 0x1B58) {
        vSpeedI_ = sinkRate();
      }
      return;
    }
    case 5: {
      if (speedI_ == 0) {
        apPhase = 6;
        return;
      }
      fLevelRoll_ = fLevelPitch_ = false;
      vSpeedI_ = 0;
      bool hold = false, climbing = false;
      std::vector<ApObstacle> obs;
      apObstacles(ap, obs);
      for (const ApObstacle& o : obs) {
        const int top = obstacleTop(o);
        if (py >= top + 500) continue;
        const int d = apDistance(o, ap);
        if (top <= py) {
          if (d < brakeDistance()) hold = true;
          continue;
        }
        if (d < 0x1F5) {  // LAB_004c2731
          apPhase = 6;
          break;
        }
        if (brakeDistance() <= d) continue;
        const int t = timeToCover(d - 500, 0);
        const int t2 = t < 0xBB9 ? 0 : t - 3000;
        const int h = int(unsigned(climbRate()) * unsigned(t2) / 1000u);
        climbing = true;
        if (top - py > h) vSpeedI_ = climbRate();
      }
      if (!climbing) {  // LAB_004c273d: to the target height (+0x318) +- 500
        if (py < ty - 500) vSpeedI_ = sinkRate();
        else if (py > ty + 500 && !hold) vSpeedI_ = -sinkRate();
      }
      return;
    }
    case 6: {  // standing: to the target height; within the sink rate * 80 ms -> FUN_004c3f20(2)
      speedMilli_ = 0;
      speedI_ = 0;
      vSpeedI_ = 0;
      const int tol = int(unsigned(sinkRate()) * 0x50u / 1000u);  // FUN_004bc9c0(0x50, 0)
      if (std::abs(ty - py) <= tol) {
        autopilot = false;
        apPhase = 0;
        apEnded = 2;
      }
      vSpeedI_ = py < ty ? sinkRate() : -sinkRate();
      return;
    }
    default:
      return;
  }
}

}  // namespace sarac
