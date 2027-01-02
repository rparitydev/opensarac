// Self test: decodes every asset of the original data and checks the game systems, the server and the network.
//   sarac_selftest [--verbose] [--times] [--list] [--only a,b*] [--shard i/N] [--require-data | --no-data] [<game dir>]
// The sections live in tests/selftest/*.cpp (one file per area); common.h has the switches, helpers and results.
#include "selftest/common.h"

int main(int argc, char** argv) {
  g_worldClockStart = 0;  // reproducible animal positions (path clock)
  bool requireData = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--verbose") || !std::strcmp(argv[i], "-v")) gVerbose = true;
    else if (!std::strcmp(argv[i], "--require-data")) requireData = true;
    else if (!std::strcmp(argv[i], "--no-data")) gNoData = true;
    else if (!std::strcmp(argv[i], "--probe-nodata")) gNoData = gProbeNoData = true;
    else if (!std::strcmp(argv[i], "--times")) gTimes = true;
    else if (!std::strcmp(argv[i], "--list")) gList = true;
    else if (!std::strcmp(argv[i], "--only") && i + 1 < argc) {
      std::string v = argv[++i];
      for (size_t a = 0, b; a <= v.size(); a = b + 1) {
        b = v.find(',', a);
        if (b == std::string::npos) b = v.size();
        if (b > a) gOnly.push_back(v.substr(a, b - a));
      }
    } else if (!std::strcmp(argv[i], "--version")) {
      std::printf("sarac_selftest (OpenSARAC) %s, protocol %u\n", OPENSARAC_VERSION, unsigned(net::kProtocolVersion));
      return 0;
    } else if (!std::strcmp(argv[i], "--shard") && i + 1 < argc) {
      if (std::sscanf(argv[++i], "%d/%d", &gShard, &gShards) != 2 || gShards <= 0 || gShard < 0 || gShard >= gShards) {
        std::fprintf(stderr, "--shard i/N with 0 <= i < N\n");
        return 2;
      }
    } else dataDir = argv[i];
  }
  if (const char* e = std::getenv("OPENSARAC_TEST_VERBOSE"); e && *e && *e != '0') gVerbose = true;
  sarac::net::Client::defaultPassword = "self test password";  // A303: the scripted clients make their accounts with it
  if (gList) gOnly = {"\x01"};  // --list: run no section, only print the names
  // the game directory: the argument, else OPENSARAC_DATA; none: only the data-free sections (--require-data: error)
  if (!dataDir && !gNoData) {
    if (const char* e = std::getenv("OPENSARAC_DATA"); e && *e) dataDir = e;
  }
  if (gNoData) dataDir = nullptr;
  if (!dataDir && requireData) {
    std::fprintf(stderr, "usage: %s [--verbose] [--times] [--list] [--only a,b*] [--shard i/N] [--require-data | --no-data] "
                 "[<game dir>]\n  --require-data: the game directory (argument or OPENSARAC_DATA) is needed\n", argv[0]);
    return 2;
  }
  gNoData = gNoData || !dataDir;
  captureStdout();
  std::string err;
  vfs = gNoData ? Vfs::empty() : Vfs::open(dataDir, &err);
  if (gNoData) dataDir = "";
  if (!vfs) {
    std::printf("FAIL open: %s\n", err.c_str());
    return finish(0, 1, "open");
  }
  if (!gNoData) std::printf("game data: %s - %s\n", dataDir, chooseEdition(*vfs, std::nullopt).describe().c_str());
  names = vfs->list();
  runAssets();
  runShipCity();
  runSea();
  runRefineries();
  runSeaFeatures();
  runSeaMore();
  runServerRules();
  runFrontEnd();
  runServerBasics();
  runNetCombat();
  runNetMines();
  runNetSubs();
  runNetCargo();
  runNetOutposts();
  runNetAnimals();
  runNetTerrain();
  runNetLaunch();
  runNetSaracInfo();
  runNetPolice();
  runNetTow();
  runNetWeapons();
  runNetSession();
  runLoad();
  runServerBooks();
  runRadioInstall();
  auto t = loadTextLines(*vfs, vfs->local("TEXT\\TEXTS.TXT"));
  const bool textOk = !gNoData && CK(t) && CK(t->size() > 300) && CK((*t)[0].rfind("0 :", 0) == 0);
  if (!gNoData)
  std::printf("entries=%zu images+fonts=%d (fail %d) texts=%d (fail %d) dialogs=%d (fail %d) objects=%d (fail %d) audio=%s TEXTS.GXT=%s\n",
              names.size(), images, imgFail, texts, txtFail, dialogs, dlgFail, objects, objFail, audioOk ? "ok" : "FAIL", textOk ? "ok" : "FAIL");
  const struct { const char* name; bool ok; } results[] = {
      {"install", installOk},
      {"img", !imgFail},
      {"txt", !txtFail},
      {"dlg", !dlgFail},
      {"obj", !objFail},
      {"flick", (flickOk)},
      {"audio", (audioOk)},
      {"cat", (catOk)},
      {"shop", (shopOk)}, {"shopList", (shopListOk)},
      {"licence", (licenceOk)},
      {"height", (heightOk)},
      {"harvest", (harvestOk)},
      {"beamLock", (beamLockOk)},
      {"dock", (dockOk)},
      {"undockMove", (undockMoveOk)},
      {"dockAll", (dockAllOk)},
      {"obBoxes", (obBoxesOk)},
      {"texBright", (texBrightOk)},
      {"refPillar", (refPillarOk)},
      {"backface", (backfaceOk)},
      {"tankSound", (tankSoundOk)},
      {"move", (moveOk)},
      {"coll", (collOk)},
      {"ship", (shipOk)},
      {"dockUi", (dockUiOk)},
      {"mode", (modeOk)},
      {"ernte", (ernteOk)},
      {"info", (infoOk)},
      {"map", (mapOk)},
      {"playerInfo", (playerInfoOk)},
      {"sonar", (sonarOk)}, {"sonarTrack", (sonarTrackOk)}, {"spriteTrack", (spriteTrackOk)}, {"ambientTrack", (ambientTrackOk)}, {"harvestTrack", (harvestTrackOk)}, {"beamTrack", (beamTrackOk)}, {"dockTrack", (dockTrackOk)}, {"policeTrack", (policeTrackOk)}, {"refineryTrack", (refineryTrackOk)}, {"animalTrack", (animalTrackOk)}, {"weaponTrack", (weaponTrackOk)}, {"blastBands", (blastBandsOk)}, {"laserTrack", (laserTrackOk)}, {"smokeTrack", (smokeTrackOk)}, {"bleedTrack", (bleedTrackOk)},
      {"blip", (blipOk)},
      {"yard", (yardOk)},
      {"meet", (meetOk)},
      {"armor", (armorOk)},
      {"upgrade", (upgradeOk)},
      {"cargo", (cargoOk)},
      {"trade", (tradeOk)},
      {"tradeScreen", (tradeScreenOk)},
      {"cityPrices", (cityPricesOk)},
      {"cityMissions", (cityMissionsOk)},
      {"salary", (salaryOk)},
      {"scores", (scoresOk)},
      {"refineryServer", (refineryServerOk)},
      {"account", (accountOk)},
      {"refill", (refillOk)},
      {"life", (lifeOk)},
      {"weapons", (weaponsOk)},
      {"weaponUp", (weaponUpOk)},
      {"emitter", (emitterOk)},
      {"guided", (guidedOk)},
      {"klp", (klpOk)},
      {"leakRate", (leakRateOk)},
      {"hud", (hudOk)},
      {"torp", (torpOk)},
      {"mines", (minesOk)},
      {"net", (netOk)},
      {"animals", (animalsOk)},
      {"hunt", (huntOk)},
      {"attack", (attackOk)},
      {"face", (faceOk)},
      {"moves", (movesOk)},
      {"cones", (conesOk)},
      {"fish", (fishOk)},
      {"ref", (refOk)},
      {"refDock", (refDockOk)},
      {"refEco", (refEcoOk)},
      {"refTrade", (refTradeOk)},
      {"refCust", (refCustOk)},
      {"tower", (towerOk)},
      {"towerFlight", (towerFlightOk)},
      {"sprite", (spriteOk)},
      {"outpost", (outpostOk)},
      {"outpostDock", (outpostDockOk)},
      {"outpostFight", (outpostFightOk)},
      {"outpostGuns", (outpostGunsOk)},
      {"outpostAlign", (outpostAlignOk)},
      {"autopilot", (autopilotOk)},
      {"autopilotScreen", (autopilotScreenOk)},
      {"teleport", (teleportOk)},
      {"scroller", (scrollOk)},
      {"camera", (cameraOk)},
      {"light", (lightOk)},
      {"capsule", (capsuleOk)},
      {"dormant", (dormantOk)}, {"messageWindow", (messageWindowOk)},
      {"worldContext", (worldContextOk)},
      {"silent", (silentOk)},
      {"keyhelp", (keyhelpOk)},
      {"help", (helpOk)},
      {"seaCargo", (seaCargoOk)},
      {"ownRemote", (ownRemoteOk)},
      {"describe", (describeOk)},
      {"seaSonar", (seaSonarOk)},
      {"options", (optionsOk)},
      {"joystick", (joystickOk)},
      {"forceFeedback", (forceFeedbackOk)},
      {"winch", (winchOk)},
      {"cheats", (cheatsOk)},
      {"seaTimer", (seaTimerOk)},
      {"particles", (particlesOk)},
      {"orbit", (orbitOk)}, {"viewCameras", (viewCamerasOk)}, {"messageBox", (messageBoxOk)},
      {"transportShips", (transportShipsOk)}, {"flightStep", (flightStepOk)},
      {"weaponCopies", (weaponCopiesOk)}, {"sonarDisplay", (sonarDisplayOk)}, {"spriteEffects", (spriteEffectsOk)}, {"seaAmbient", (seaAmbientOk)}, {"harvestList", (harvestListOk)}, {"harvestBeam", (harvestBeamOk)}, {"dockRun", (dockRunOk)}, {"fixmathHelpers", (fixmathHelpersOk)}, {"winchTow", (winchTowOk)}, {"policeNet", (policeNetOk)}, {"outpostLinks", (outpostLinksOk)}, {"refineryLinks", (refineryLinksOk)}, {"carcassPieces", (carcassPiecesOk)}, {"animalGrid", (animalGridOk)}, {"blastRules", (blastRulesOk)}, {"torpedoSteps", (torpedoStepsOk)}, {"outpostLasers", (outpostLasersOk)}, {"mineContact", (mineContactOk)}, {"serverMineReach", (serverMineReachOk)}, {"depthChargeReach", (depthChargeReachOk)}, {"smokeTrails", (smokeTrailsOk)}, {"animalBleeds", (animalBleedsOk)},
      {"depth", (depthOk)},
      {"artifact", (artifactOk)},
      {"cloak", (cloakOk)},
      {"points", (pointsOk)},
      {"regrow", (regrowOk)},
      {"beacon", (beaconOk)},
      {"refSale", (refSaleOk)},
      {"refLevel", (levelOk)},
      {"drag", (dragOk)},
      {"mark", (markOk)},
      {"noEnergy", (noEnergyOk)},
      {"caught", (caughtOk)},
      {"desc", (descOk)},
      {"police", (policeOk)},
      {"button", (buttonOk)},
      {"intro", (introOk)},
      {"box", (boxOk)},
      {"keys", (keysOk)},
      {"text", (textOk)},
      {"db", (dbOk)},
      {"transport", (transportOk)},
      {"protocol", (protocolOk)}, {"versionNote", (versionNoteOk)},
      {"version", (versionOk)},
      {"edition", (editionOk)},
      {"editionData", (editionDataOk)},
      {"serverArgs", (serverArgsOk)}, {"dbWriteFail", (dbWriteFailOk)}, {"server", (serverOk)}, {"auth", (authOk)}, {"address", (addressOk)}, {"accounts", (accountsOk)},
      {"substate", (substateOk)},
      {"remote", (remoteOk)},
      {"combat", (combatOk)},
      {"netCombat", (netCombatOk)},
      {"netMines", (netMinesOk)},
      {"netWeapons", (netWeaponsOk)},
      {"weaponCopyTrack", (weaponCopyTrackOk)},
      {"netSubs", (netSubsOk)},
      {"netCargo", (netCargoOk)},
      {"netOutposts", (netOutpostsOk)},
      {"netPolice", (netPoliceOk)},
      {"netAnimals", (netAnimalsOk)},
      {"netTerrain", (netTerrainOk)},
      {"netCityGates", (netCityGatesOk)},
      {"netLauncher", (netLauncherOk)},
      {"receiverFx", (receiverFxOk)},
      {"saracInfo", (saracInfoOk)},
      {"netCatch", (netCatchOk)},
      {"netTow", (netTowOk)},
      {"combatMode", (combatModeOk)},
      {"radio", (radioOk)},
      {"radioUi", (radioUiOk)},
      {"combatStart", (combatStartOk)},
      {"netMenu", (netMenuOk)}, {"onlineSession", (onlineSessionOk)}, {"sessionTrack", (sessionTrackOk)}, {"frontEndTrack", (frontEndTrackOk)}, {"netLost", (netLostOk)}, {"serverPrompt", (serverPromptOk)}, {"seal", (sealOk)}, {"relay", (relayOk)}, {"deviceKeyFile", (deviceKeyFileOk)}, {"keyLogin", (keyLoginOk)}, {"wideScene", (wideSceneOk)},
      {"screenSize", (screenSizeOk)}, {"screenOptions", (screenOptionsOk)}, {"screenBorders", (screenBordersOk)}, {"cabinSides", (cabinSidesOk)}, {"cityWide", (cityWideOk)}, {"menuScene", (menuSceneOk)}, {"wideBackdrop", (wideBackdropOk)},
      {"fuzz", (fuzzOk)},
      {"soak", (soakOk)}, {"soak2", (soak2Ok)}, {"damageBook", (damageBookOk)}, {"moveHonest", (moveHonestOk)}, {"moveCheat", (moveCheatOk)}, {"animalHonest", (animalHonestOk)}, {"animalCheat", (animalCheatOk)}, {"chatFlood", (chatFloodOk)}, {"lifeBook", (lifeBookOk)}, {"throttleHonest", (throttleHonestOk)}, {"artifactTime", (artifactTimeOk)}, {"noiseCheck", (noiseCheckOk)}, {"ramHonest", (ramHonestOk)}, {"ramCheat", (ramCheatOk)}, {"weaponHonest", (weaponHonestOk)}, {"weaponCheat", (weaponCheatOk)}, {"policeHonest", (policeHonestOk)}, {"torpedoSim", (torpedoSimOk)}, {"towerHonest", (towerHonestOk)}, {"crashHonest", (crashHonestOk)}, {"policeShotHonest", (policeShotHonestOk)}};
  int passed = 0, total = 0;
  std::string failed;
  if (gList) {
    std::fflush(stdout);
    if (gSavedStdout >= 0) sysDup2(gSavedStdout, sysFileno(stdout));
    for (const auto& r : results) std::printf("%s\n", r.name);
    return 0;
  }
  for (const auto& r : results) {
    if (!counted(r.name)) continue;
    ++total;
    if (r.ok) ++passed;
    else failed += std::string(failed.empty() ? "" : ", ") + r.name;
  }
  return finish(passed, total, failed);
}
