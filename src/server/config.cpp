#include "server/config.h"

#include "core/parse_number.h"
#include "net/auth.h"

#include <algorithm>
#include <cstdlib>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <type_traits>

namespace sarac::server {
namespace {

std::string trim(std::string text) {
  auto sp = [](unsigned char ch) { return std::isspace(ch) != 0; };
  text.erase(text.begin(), std::find_if_not(text.begin(), text.end(), sp));
  text.erase(std::find_if_not(text.rbegin(), text.rend(), sp).base(), text.end());
  return text;
}

std::string lower(std::string text) {
  for (auto& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return text;
}

bool toInt(const std::string& text, long lo, long hi, long& out) {
  const std::optional<long long> value = parseInteger(text, lo, hi);
  if (value) out = static_cast<long>(*value);
  return value.has_value();
}

}  // namespace

bool parseConfig(const std::string& text, Config& cfg, std::string* err) {
  std::istringstream in(text);
  std::string line;
  int no = 0;
  auto bad = [&](const std::string& what) {
    if (err) *err = "line " + std::to_string(no) + ": " + what;
    return false;
  };
  while (std::getline(in, line)) {
    ++no;
    if (auto comment = line.find(';'); comment != std::string::npos) line.erase(comment);
    line = trim(line);
    if (line.empty()) continue;
    const auto eq = line.find('=');
    if (eq == std::string::npos) return bad("expected 'Key = value'");
    const std::string key = lower(trim(line.substr(0, eq)));
    std::string val = trim(line.substr(eq + 1));
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
    long number = 0;
    auto num = [&](long lo, long hi, auto& field) {
      if (!toInt(val, lo, hi, number)) return bad("invalid value for " + key);
      field = static_cast<std::remove_reference_t<decltype(field)>>(number);
      return true;
    };
    if (key == "port") { if (!num(1, 65535, cfg.port)) return false; }
    else if (key == "database") cfg.database = val;
    else if (key == "gamedir") cfg.gameDir = val;
    else if (key == "economydir") cfg.economyDir = val;
    else if (key == "economysaveseconds") { if (!num(1, 86400, cfg.economySaveSeconds)) return false; }
    else if (key == "reportdir") cfg.reportDir = val;
    else if (key == "downloadurl") cfg.downloadUrl = val;
    else if (key == "minesaveseconds") { if (!num(1, 86400, cfg.mineSaveSeconds)) return false; }
    else if (key == "gamemode") { if (!num(0, 255, cfg.gameMode)) return false; }
    else if (key == "maxplayers") { if (!num(1, 4000, cfg.maxPlayers)) return false; }
    else if (key == "maxcombatplayers") { if (!num(1, 4000, cfg.maxCombatPlayers)) return false; }
    else if (key == "playerofflinelifedays") { if (!num(0, 100000, cfg.playerOfflineLifeDays)) return false; }
    else if (key == "arena") { if (!num(1, 10, cfg.arena)) return false; }
    else if (key == "bandwidthbytespersec") { if (!num(100, 1000000, cfg.bandwidthBytesPerSec)) return false; }
    else if (key == "maxspeedcmpers") { if (!num(100, 1000000, cfg.maxSpeedCmPerS)) return false; }
    else if (key == "towspeedpercent") { if (!num(1, 100, cfg.towSpeedPercent)) return false; }
    else if (key == "towreportslackms") { if (!num(0, 10000, cfg.towReportSlackMs)) return false; }
    else if (key == "jumpreachcm") { if (!num(100, 1000000, cfg.jumpReachCm)) return false; }
    else if (key == "hitackms") { if (!num(250, 60000, cfg.hitAckMs)) return false; }
    else if (key == "hitkillgracems") { if (!num(250, 60000, cfg.hitKillGraceMs)) return false; }
    else if (key == "hitklppad") { if (!num(0, 64, cfg.hitKlpPad)) return false; }
    else if (key == "movewindowms") { if (!num(250, 60000, cfg.moveWindowMs)) return false; }
    else if (key == "movetolerancepercent") { if (!num(0, 1000, cfg.moveTolerancePercent)) return false; }
    else if (key == "moveslackcm") { if (!num(0, 100000, cfg.moveSlackCm)) return false; }
    else if (key == "movepushcm") { if (!num(0, 100000, cfg.movePushCm)) return false; }
    else if (key == "groundslackcm") { if (!num(0, 100000, cfg.groundSlackCm)) return false; }
    else if (key == "futureslackms") { if (!num(0, 600000, cfg.futureSlackMs)) return false; }
    else if (key == "chatperminute") { if (!num(1, 100000, cfg.chatPerMinute)) return false; }
    else if (key == "chatburst") { if (!num(1, 100000, cfg.chatBurst)) return false; }
    else if (key == "ramcontactslackcm") { if (!num(0, 100000, cfg.ramContactSlackCm)) return false; }
    else if (key == "ramcontactspeedpercent") { if (!num(0, 1000, cfg.ramContactSpeedPercent)) return false; }
    else if (key == "ramimpactslackcm") { if (!num(0, 100000, cfg.ramImpactSlackCm)) return false; }
    else if (key == "ramimpactspeedpercent") { if (!num(0, 1000, cfg.ramImpactSpeedPercent)) return false; }
    else if (key == "dockcontactslackcm") { if (!num(0, 100000, cfg.dockContactSlackCm)) return false; }
    else if (key == "dockposslackcm") { if (!num(0, 100000, cfg.dockPosSlackCm)) return false; }
    else if (key == "weaponlaunchslackcm") { if (!num(0, 100000, cfg.weaponLaunchSlackCm)) return false; }
    else if (key == "weaponlaunchms") { if (!num(0, 10000, cfg.weaponLaunchMs)) return false; }
    else if (key == "weaponposslackcm") { if (!num(0, 100000, cfg.weaponPosSlackCm)) return false; }
    else if (key == "weaponspeedslack") { if (!num(0, 10000, cfg.weaponSpeedSlack)) return false; }
    else if (key == "weaponturnslackmrad") { if (!num(0, 3142, cfg.weaponTurnSlackMrad)) return false; }
    else if (key == "weaponrangeslackcm") { if (!num(0, 100000, cfg.weaponRangeSlackCm)) return false; }
    else if (key == "weaponholdslackms") { if (!num(0, 10000, cfg.weaponHoldSlackMs)) return false; }
    else if (key == "weapontowerms") { if (!num(0, 60000, cfg.weaponTowerMs)) return false; }
    else if (key == "checkweapons") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkWeapons = flag != 0;
    }
    else if (key == "towerhitmargincm") { if (!num(0, 10000, cfg.towerHitMarginCm)) return false; }
    else if (key == "towerlaunchlagms") { if (!num(0, 10000, cfg.towerLaunchLagMs)) return false; }
    else if (key == "towerlaunchwindowms") { if (!num(0, 10000, cfg.towerLaunchWindowMs)) return false; }
    else if (key == "towerlaunchstepms") { if (!num(10, 10000, cfg.towerLaunchStepMs)) return false; }
    else if (key == "towerotherscm") { if (!num(0, 100000, cfg.towerOthersCm)) return false; }
    else if (key == "towertracegapms") { if (!num(20, 60000, cfg.towerTraceGapMs)) return false; }
    else if (key == "towerhitackms") { if (!num(0, 60000, cfg.towerHitAckMs)) return false; }
    else if (key == "crashstopslack") { if (!num(0, 10000, cfg.crashStopSlack)) return false; }
    else if (key == "crashcontactcm") { if (!num(0, 5000, cfg.crashContactCm)) return false; }
    else if (key == "crashgapms") { if (!num(20, 10000, cfg.crashGapMs)) return false; }
    else if (key == "crashvelchange") { if (!num(0, 100000, cfg.crashVelChange)) return false; }
    else if (key == "crashgroundcm") { if (!num(0, 1000, cfg.crashGroundCm)) return false; }
    else if (key == "envhitackms") { if (!num(0, 60000, cfg.envHitAckMs)) return false; }
    else if (key == "policestartgracems") { if (!num(0, 600000, cfg.policeStartGraceMs)) return false; }
    else if (key == "policesectormargincm") { if (!num(0, 100000, cfg.policeSectorMarginCm)) return false; }
    else if (key == "policehitwindowms") { if (!num(1000, 600000, cfg.policeHitWindowMs)) return false; }
    else if (key == "runpolice") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.runPolice = flag != 0;
    }
    else if (key == "checkcrashes") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkCrashes = flag != 0;
    }
    else if (key == "checktowerhits") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkTowerHits = flag != 0;
    }
    else if (key == "escorttolerancepercent") { if (!num(0, 1000, cfg.escortTolerancePercent)) return false; }
    else if (key == "escortslackcm") { if (!num(0, 100000, cfg.escortSlackCm)) return false; }
    else if (key == "escortliftcm") { if (!num(0, 100000, cfg.escortLiftCm)) return false; }
    else if (key == "checkescorts") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkEscorts = flag != 0;
    }
    else if (key == "checknoise") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkNoise = flag != 0;
    }
    else if (key == "ramspeedwindowms") { if (!num(0, 10000, cfg.ramSpeedWindowMs)) return false; }
    else if (key == "ramextrapolatems") { if (!num(0, 5000, cfg.ramExtrapolateMs)) return false; }
    else if (key == "artifactslackms") { if (!num(0, 600000, cfg.artifactSlackMs)) return false; }
    else if (key == "artifactsavems") { if (!num(0, 3600000, cfg.artifactSaveMs)) return false; }
    else if (key == "lifeslackunits") { if (!num(0, 1000, cfg.lifeSlackUnits)) return false; }
    else if (key == "lifegapms") { if (!num(0, 600000, cfg.lifeGapMs)) return false; }
    else if (key == "checklife") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkLife = flag != 0;
    }
    else if (key == "checkmoves") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkMoves = flag != 0;
    }
    else if (key == "checkjumps") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkJumps = flag != 0;
    }
    else if (key == "checkstartplace") {
      int flag = 1;
      if (!num(0, 1, flag)) return false;
      cfg.checkStartPlace = flag != 0;
    }
    else if (key == "logintimeoutms") { if (!num(100, 600000, cfg.loginTimeoutMs)) return false; }
    else if (key == "authtimeoutms") { if (!num(1000, 600000, cfg.authTimeoutMs)) return false; }
    else if (key == "passworditerations") {
      if (!num(int(net::auth::kMinIterations), int(net::auth::kMaxIterations), cfg.passwordIterations)) return false;
    }
    else if (key == "maxdevicekeys") { if (!num(0, 64, cfg.maxDeviceKeys)) return false; }
    else if (key == "authfailuresperaddress") { if (!num(0, 100000, cfg.authFailuresPerAddress)) return false; }
    else if (key == "newaccountsperaddress") { if (!num(0, 100000, cfg.newAccountsPerAddress)) return false; }
    else if (key == "authwindowms") { if (!num(1000, 86400000, cfg.authWindowMs)) return false; }
    else if (key == "maxpendingperaddress") { if (!num(0, 100000, cfg.maxPendingPerAddress)) return false; }
    else cfg.extra[key] = val;
  }
  return true;
}

bool loadConfig(const std::string& path, Config& cfg, std::string* err) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    if (err) *err = "cannot read " + path;
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  return parseConfig(ss.str(), cfg, err);
}

}  // namespace sarac::server
