// Server configuration. File format like the original server configuration: `Key = value ; comment`,
// keys case-insensitive, unknown keys kept for later. Defaults = values of the original configuration.
// docs/server.md
#pragma once
#include <cstdint>
#include <map>
#include <string>

#include "net/address.h"
#include "opensarac_version.h"

namespace sarac::server {

struct Config {
  uint16_t port = net::kDefaultPort;  // own default
  std::string database = "sqlite:sarac_server.db";
  std::string gameDir;
#ifdef SARAC_DEFAULT_ECONOMY_DIR
  std::string economyDir = SARAC_DEFAULT_ECONOMY_DIR;  // EconomyDir: prices.cfg + city files (server/city_economy.h)
#else
  std::string economyDir = "config/server";
#endif
  int economySaveSeconds = 60;      // own: changed city stocks are written to the database at most this often
  int mineSaveSeconds = 60;         // own (A217): the mines are written to the database at most this often              // own (A216): original game files (terrain, ship models) for the server's mines
  int gameMode = 10;                // game-type table: 0 demo, 1 team combat, 2 free for all, 10.. full game
  int maxPlayers = 400;             // original MaxPlayers (full game)
  int maxCombatPlayers = 40;        // original MaxCombatPlayers
  int playerOfflineLifeDays = 180;  // original PlayerOfflineLifeDays
  int loginTimeoutMs = 10000;       // **assumption** A207 (own): connection without Hello is closed
  // own (A303): password login (docs/server.md "Accounts"); a limit of 0 switches it off
  int authTimeoutMs = 120000;       // time to type the password after Hello
  int passwordIterations = 600000;  // PBKDF2 rounds of new accounts (the client works them off, not the server)
  int maxDeviceKeys = 8;            // A313: device keys per account (0: no key logins)
  int authFailuresPerAddress = 10;  // wrong passwords per address ...
  int newAccountsPerAddress = 20;   // ... and new accounts per address within the window
  int authWindowMs = 600000;
  int maxPendingPerAddress = 20;    // connections of one address that are not logged in yet
  int arena = 1;                    // combat games: arena 1..10 (original: game name number, else 1)
  int bandwidthBytesPerSec = 1800;  // original: at most 1800 bytes/s per player and direction
  std::string downloadUrl = OPENSARAC_RELEASES_URL;  // I27: named to clients of another version (empty: none)
  std::string reportDir = "SARAC";   // player reports *.rep + index sarac.rep
  int maxSpeedCmPerS = 5000;        // **assumption** A208: fastest ship 100 km/h x 1.5 afterburner = 4167 cm/s + margin
  // own (A223): a tow pair moves at most this share of maxSpeedCmPerS - FUN_004bc190 Player_MaxSpeeds while
  // towing: (100 - winch damage %) * v / 400, i.e. at most v / 4, then the afterburner x 1.5 (in maxSpeed)
  int towSpeedPercent = 25;
  // own (A278): reports of a towed station up to this long after a tow pair began / ended may still carry the
  // old state (clock sync and latency); they neither end the pair nor count as a correction
  int towReportSlackMs = 500;
  int jumpReachCm = 5000;           // own (A259): |dx| + |dz| between a paid teleporter's target and the jump report
  bool checkJumps = true;           // own (A259): jump reports only after a jump the server knows (0 = as before)
  bool checkStartPlace = true;      // own (I23, A307): the first report of a session at the start city's chosen gate
  // own (A281): the damage book - a delivered hit (HitsTaken) not confirmed by a cargo report within
  // hitAckMs is booked by the server itself; a SARAC whose booked damage destroys it must report its destruction
  // within hitKillGraceMs, else the server destroys it; hitKlpPad = extra shares in the KLP split of the lower bound
  int hitAckMs = 3000;
  int hitKillGraceMs = 3000;
  int hitKlpPad = 4;
  // own (A282): movement check with the ship's own speeds (game/move_rules.h) over a window of reports -
  // measured with the real submarine model (selftest moveHonest): single reports reach 2.6x the model's speed when a
  // collision pushes the SARAC (about 1000 cm), from five reports (1.3 s) on the share stays below 1
  bool checkMoves = true;
  int moveWindowMs = 4000;
  int moveTolerancePercent = 10;
  int moveSlackCm = 300;
  int movePushCm = 1500;
  int groundSlackCm = 300;
  // own (A284): radio flood limit per player (ChatSay, ChatPrivate, ChatFind, ReportPlayer together) - a
  // token bucket refilled with chatPerMinute up to chatBurst; the rest is dropped (refusedChatFlood)
  // own (A208): a position report whose network time is more than this ahead of the server is refused (corrected) -
  // the client's clock estimate is good to half a round trip (ClockSync)
  int futureSlackMs = 1000;
  int chatPerMinute = 60;
  int chatBurst = 20;
  // own (A288): the ram check (ram_check.h RamTolerance) - both reports moved on to the hit's arrival (at most
  // ramExtrapolateMs), the highest speed and the closest approach of the reports within ramSpeedWindowMs; measured
  // with real clients (selftest ramHonest)
  // own (A289): the weapon entries fly by the client's rules (server/weapon_check.h WeaponTolerance)
  bool checkWeapons = true;
  int weaponLaunchSlackCm = 300, weaponLaunchMs = 400, weaponPosSlackCm = 100, weaponSpeedSlack = 60;
  int weaponTurnSlackMrad = 10, weaponRangeSlackCm = 500, weaponHoldSlackMs = 600, weaponTowerMs = 5000;
  // own (A289): the escort path of the attacking police boats (server/police.h escortBound)
  bool checkEscorts = true;
  int escortTolerancePercent = 10, escortSlackCm = 300, escortLiftCm = 200;
  // own (A291): the server flies the tower torpedoes (server/tower_check.h TowerTolerance); a sure hit
  // not reported by the victim (EnvHit) within towerHitAckMs is delivered by the server
  bool checkTowerHits = true;
  int towerHitMarginCm = 100, towerLaunchLagMs = 0, towerLaunchWindowMs = 300, towerLaunchStepMs = 50;
  int towerOthersCm = 2000, towerTraceGapMs = 1000, towerHitAckMs = 2000;
  // own (A292): collision damage proven from two reports (server/crash_check.h CrashTolerance), the own
  // damage of a ram; reported by the client (EnvHit 2..4) or delivered after envHitAckMs
  bool checkCrashes = true;
  int crashStopSlack = 100, crashContactCm = 300, crashGapMs = 600, crashVelChange = 6000, crashGroundCm = 30;
  int envHitAckMs = 2000;
  // own (A293): the server runs the boats attacking a station (server/tower_check.h PoliceChase), decides
  // their shots (PoliceFire) and flies the torpedoes (sure hit without EnvHit 5 -> delivered after TowerHitAckMs); an
  // enemy within the sector (by PoliceSectorMarginCm) is attacked after PoliceStartGraceMs without the client's 0x29,
  // his stop (0x2A) refused; EnvHit 5 only for a shot of that boat at him within PoliceHitWindowMs
  bool runPolice = true;
  int policeStartGraceMs = 3000, policeSectorMarginCm = 2000, policeHitWindowMs = 30000;
  bool checkNoise = true;  // own (A288): the noise computed by the server (noiseCheck); off = the class range
  int ramContactSlackCm = 300, ramContactSpeedPercent = 0, ramImpactSlackCm = 200, ramImpactSpeedPercent = 0;
  int ramExtrapolateMs = 1000, ramSpeedWindowMs = 1000;
  int dockContactSlackCm = 500, dockPosSlackCm = 1000;  // the dock request (ram_check.h dockPlausible)
  // own (A285): oxygen and energy with the client's model (game/lifesupport) from the reported states - a
  // lower bound of the consumption (throttle and light unknown: engine base only, no light). A report with more units
  // than the server's than lifeSlackUnits is refused (refusedLife), up to that the server's copy goes back (lifeSynced);
  // between two reports at most lifeGapMs count (a client whose world stands: loading screen)
  bool checkLife = true;
  // own (A287): the artifacts' used time is counted by the server (every installed one at sea with energy);
  // a report up to artifactSlackMs behind takes the server's time silently, farther behind gets the copy back; an
  // artifact goes on the server artifactSlackMs after its lifetime (the client removes it itself); saved at most every
  // artifactSaveMs
  int artifactSlackMs = 2000;
  int artifactSaveMs = 10000;
  int lifeSlackUnits = 1;
  int lifeGapMs = 10000;
  std::map<std::string, std::string> extra;  // all other keys (lower case)

  bool combat() const { return gameMode == 1 || gameMode == 2; }
  int playerLimit() const { return combat() ? maxCombatPlayers : maxPlayers; }
};

// Parses the text of a configuration file over `base`; false + message (with line number) on a malformed line or value.
bool parseConfig(const std::string& text, Config& cfg, std::string* err = nullptr);
bool loadConfig(const std::string& path, Config& cfg, std::string* err = nullptr);

}  // namespace sarac::server
