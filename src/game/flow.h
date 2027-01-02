// Front-end state machine reproducing the original screen flow (docs/gameplay/01_game_flow.md):
//   Intro -> CODENAME -> ENTER (main menu) -> [CREDITS] -> TITLES -> SEL_CITY -> BREEFING -> World
// SDL-free: the platform layer forwards input and calls update()/draw().
#pragma once
#include <array>
#include <cstdint>
#include <ctime>
#include <functional>
#include <vector>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <utility>

#include "core/catalog.h"
#include "game/radio.h"
#include "game/report.h"
#include "game/audio.h"
#include "game/save.h"
#include "game/drydock.h"
#include "game/inventory.h"
#include "game/refinery_ui.h"
#include "game/agents.h"
#include "game/joystick.h"
#include "game/keymap.h"
#include "game/shipyard.h"
#include "game/teleport.h"
#include "game/points.h"
#include "game/shop.h"
#include "game/sub.h"
#include "game/trade.h"
#include "game/ui.h"

namespace sarac {
class PrivateChat;
class Vfs;

enum class GameMode { Full = 1, Demo = 4, TeamCombat = 0x82, FreeForAll = 0x83 };  // DAT_0063971c

std::string utf8ToLatin(const std::string& s);  // UTF-8 -> cp1252 (fonts are cp1252-indexed)

// FUN_0057925b: the MSVC atol - blanks skipped, optional sign, digits in a 32-bit int without overflow check (wraps)
long msvcAtol(const std::string& t);

class FrontEnd {
 public:
  enum class State { Intro, CodeName, MainMenu, Credits, Titles, SelectCity, Briefing, World, City, Department, Refinery, Navigation, Options, AskPay, AskJoin, NetEnter, CombatSarac, Scores, RadioScreen, NetLost, Quit };

  explicit FrontEnd(const Vfs& vfs);  // language: vfs.edition() (core/edition.h)

  void update(uint32_t nowMs);
  void draw(Framebuffer& fb);
  void mouseMove(int x, int y);
  void click(int x, int y, bool shift = false);  // complete click (press + release)
  // mouse button down from the platform: text buttons ('d', FUN_0055df40) only fire when released over themselves
  // (event 1 press -> +0x34, event 2 release inside -> 0x1D for the handler); everything else acts at once
  void pressAt(int x, int y, bool shift = false);
  void release(int x, int y);         // left button up: drop a dragged cargo item (event 0x2D)  // shift: select all bays of one kind (original modifier flag 4)
  void key(int sdlKeycode);           // ESC, RETURN, BACKSPACE handled
  void text(const std::string& utf8);  // typed characters
  bool wantsTextInput() const {
    return pw_.active || sp_.active || (sub_ && sub_->kind == 1) || (view_ && view_->focusInput >= 0);
  }
  bool quit() const { return state_ == State::Quit; }
  // FUN_00472180 loading screen on the way to the sea (city / outpost / dormant); the world is neither run nor drawn
  bool seaLoading() const { return state_ == State::World && seaLoad_.active; }
  // at sea and the SARAC stands at its place: not while leaving a city still waits for its gate, nor before a dormant
  // save is put back - until then the world has its start place beside Gabriel or the place of the last docking, which
  // must not be reported to a server (it would refuse the way to the real place as an unknown jump)
  bool seaPlaced() const { return state_ == State::World && !leaveCityRequested && !resumeAtSea; }
  State state() const { return state_; }
  void jumpTo(State s) { enter(s); }   // for tests and screenshots
  // Multiplayer: with a server address "Spiel" opens DLG\LOGIN\NET_ENT.DLG (FUN_00474090) instead of starting at
  // once; the platform connects (takeNetRequest) and reports the steps: "Verbinde..." -> 1 "Ok" / 2 "Gescheitert",
  // login -> 3 "Erfolgreich" / 4 "Gescheitert" (FUN_00475350 / FUN_00476130 / FUN_004763c0). After a failure a click or
  // a key leads back to CODENAME; online the game starts in the mode the server plays (netOnline).
  std::string netAddress;
  // DAT_005ddce0: arena / game instance 1..10 (command line /Arena:n, 0 -> 1; CODENAME.DLG combo 20, FUN_004c5cd0 event
  // 0x15: = combo +0x88), sent in the login (Hello.arena)
  int arena = 1;
  enum class NetStep { ConnectOk, ConnectFailed, LoginOk, LoginFailed };
  bool takeNetRequest() { const bool r = netRequest_; netRequest_ = false; return r; }
  void netProgress(NetStep s, const std::string& reason = {});
  void netOnline(GameMode serverMode);
  // Net_StatusScreen FUN_00474200 with the "connection lost" bit (DAT_0064efdc & 2, VCNSERVCMD_FATALLOSTCONNECTION):
  // DLG\LOGIN\NET_EX.DLG, texts 183 / 184 centred in font 21 (FUN_00474600); "Exit" or Return close it
  // (FUN_004c5bd0 0x1D / 0x16 Return). The original then ends the game (FUN_00474130 returns 0); OpenSARAC goes back
  // to the login, where "Spiel" connects again. **own addition** A308
  void netLost();
  bool netFailed() const { return netFailed_; }
  // A303 (own): the password of the login, typed on NET_ENT.DLG while the server waits for it. The platform opens the
  // prompt, draws it (own texts) and fetches the typed password once.
  struct PasswordPrompt {
    bool active = false, newAccount = false, repeat = false;
    bool change = false;  // A310: the old password is typed (F3), now the new one (and its repeat)
    std::string note;  // key of an own text: why it has to be typed again
    size_t chars = 0;  // typed characters
  };
  void askPassword(bool newAccount);
  const PasswordPrompt& passwordPrompt() const { return pw_; }
  std::optional<std::string> takePassword() { auto p = std::move(pwDone_); pwDone_.reset(); return p; }
  // A310: the new password when F3 asked for a change (taken together with takePassword)
  std::optional<std::string> takeNewPassword() { auto p = std::move(pwNewDone_); pwNewDone_.reset(); return p; }
  // own texts shown after a failed login (config/lang keys with their {1}.. arguments), one per line
  struct NoteLine { std::string key; std::vector<std::string> args; };
  void setLoginNote(const std::string& key) {
    loginNote_.clear();
    if (!key.empty()) loginNote_.push_back({key, {}});
  }
  void setLoginNote(std::vector<NoteLine> lines) { loginNote_ = std::move(lines); }
  // A309 (own): the server of online play, chosen on CODENAME. A line at the bottom (drawn by the platform with
  // own texts) names it; F2 or a click on the line opens a prompt: type host[:port], Up / Down step through the saved
  // servers, Delete removes the one shown, Return takes it (empty: single player), Esc cancels. The platform keeps
  // the choice and the saved servers in opensarac.cfg (takeServerChoice, takeFavoritesChanged).
  struct ServerPrompt {
    bool active = false;
    std::string text;  // typed or chosen address
    int fav = -1;      // index of the saved server shown, -1: typed
    std::string note;  // key of an own text: why it was not taken
  };
  static constexpr size_t kMaxFavorites = 8, kMaxServerChars = 100;
  static constexpr int kServerLineY = 438, kServerLineH = 24;
  std::vector<std::string> favorites;                    // the saved servers, the last used first
  std::function<bool(const std::string&)> validServer;  // the platform's address check (net::parseAddress)
  void openServerPrompt();
  const ServerPrompt& serverPrompt() const { return sp_; }
  std::optional<std::string> takeServerChoice() { auto c = std::move(spDone_); spDone_.reset(); return c; }
  bool takeFavoritesChanged() { return std::exchange(favoritesChanged_, false); }
  const std::vector<NoteLine>& loginNote() const { return loginNote_; }
  // Leaving a combat game (Sea_ScreenReturn FUN_00479d10 case 6 -> FUN_00479e40 -> Game_ExitWorld FUN_00472530):
  // DLG\LOGIN\SCORES.DLG (handler FUN_004c9d50) with the own entry, online the best ten of the server (original 0x23)
  // and in team combat the four teams; "Exit" -> FUN_00479f90 -> FUN_00471f50 -> CODENAME
  struct ScoreEntry { std::string name; int rank = 0, kills = 0, downed = 0, crashes = 0; long points = 0; };
  // own = kills, downed, crashes of the agent (World::scoreRows row 0); teams: kills, downed, crashes per city
  void openScores(bool online, const std::array<int, 3>& own, const std::array<std::array<int, 3>, 4>& teams);
  // Radio screen Strg+R (FUN_0045fd40 -> Dept_OpenAgents FUN_004795e0 at sea: DLG\CHAT\CHAT_SUB.DLG, handler
  // Chat_Handler FUN_004e8ad0): pages 37 Funk (list 30), 38 Kanäle (31), 39 Teilnehmer (32); memories 1..4 / 11..14,
  // active memory switch 80 / 81..84, input 50; 46 / Esc back to the sea. The radio belongs to the world.
  struct RadioLink {
    Radio* radio = nullptr;
    bool combat = false, jammed = false, ownJammer = false;
    bool descrambler = false;  // DAT_00603b68 (World::descrambler)
    // DAT_005dbd44 != 0: the radio dialog belongs to a city (Player +0x3CC): the agents' room CHAT_CIT / CHAT_PIR
    // (A54, online; offline the AgentMeet). The jammer (DAT_00603b64) has no effect on the radio there
    // (FUN_004e7180 / FUN_004e6820 / FUN_004e81f0 / FUN_0041e700), the city variants of the dialogs open (CHAT_R_C,
    // CHAT_RSC, CHAT_PRC), 47 is off, no key commands (+0x3CC != 0), 46 / Esc back to the departments
    bool inCity = false;
    int ownCity = 0;
    std::string square;                           // map square of the SARAC (FUN_0054f3a0, "%c%d%d")
    std::function<void(const std::string&)> say;  // World::radioSay
    std::function<void(const std::string&)> find;  // online: 0xB3 FUN_004ae0c0 to the server; empty offline
    PrivateChat* priv = nullptr;                    // online: private chat (dialogs CHAT_PRS / CHAT_PRV, button 45)
    std::function<void(int)> invite;                // Chat_OpenPrivate FUN_004e4b00 (station)
    int ownStation = 0;
    // online (DAT_005c6010): "Melde Spieler" 0x93 / 0x94 (FUN_0041f720) to the server; empty offline (nothing sent)
    std::function<void(const PlayerReport::Out&)> report;
  };
  // private chat dialogs follow the PrivateChat state (the platform calls it every frame, update() as well)
  void radioPrivatePoll();
  // the platform hands over the radio and the private chat once online, so that an invitation also opens CHAT_PRV
  // over a city / outpost / refinery dialog without the radio screen having been opened (FUN_004796e0)
  void setPrivateChat(Radio* radio, PrivateChat* priv) {
    radioLink_.radio = radio;  // the current world's (also after a reconnect)
    radioLink_.priv = priv;
  }
  // Private_Receive FUN_0041ebb0 (A237): "a dialog is open" = FUN_00430ef0 != 0, the top of the dialog stack -
  // every front-end screen except the cockpit at sea; atOutpost = Player +0x3CD (docked at an outpost); atSea = not in a
  // city (+0x3CC == 0)
  bool privateDialogOpen() const { return view_ && state_ != State::World; }
  bool radioAtOutpost() const { return currentOutpost >= 0 && (state_ == State::Department || state_ == State::City); }
  bool radioAtSea() const {  // the city screens (also the join / pay questions at the gate, FUN_00471e40)
    const bool cityScreen = state_ == State::City || state_ == State::Department || state_ == State::AskJoin ||
                            state_ == State::AskPay || (state_ == State::RadioScreen && radioLink_.inCity);
    return !(currentOutpost < 0 && currentCity >= 0 && cityScreen);
  }
  void openRadioScreen(const RadioLink& l);
  // A54: online the platform fills the link for the city's agents' room (Agententreff 21..30 in SEL_DEP ->
  // FUN_004795e0 with +0x3CC != 0); empty or false -> the offline AgentMeet
  std::function<bool(RadioLink&)> cityRadio;
  bool radioInCity() const { return state_ == State::RadioScreen && radioLink_.inCity; }
  void radioLeave();  // 46 / Esc (0x2E): back to the sea, from the agents' room back to the departments (SEL_DEP)
  int radioPage() const { return radioPage_; }
  void radioRefresh();  // FUN_004e7180 (rows, list); the platform calls it when messages arrive
  // answer of the agent search (0xB4 station / 0xB5 busy, event 0x2A to the chat dialog): ignored when the radio screen
  // is not open
  void radioSearchAnswer(int station, bool busy);
  int radioInvite() const { return radioInvite_; }
  // Chat_SaveLog FUN_0041e700 (button 43): appends the current channel to chat.log ("at"); text of the file returned
  // for tests. **assumption** A231: the file lies next to the agents directory (saveDir/..), not in the game folder
  std::string radioSaveLog();
  bool takeScoresRequest() { const bool r = scoresRequest_; scoresRequest_ = false; return r; }
  void scoresReceived(const std::vector<ScoreEntry>& others);
  std::vector<std::string> debugScoreLines() const;  // tests: the rows of list 1
  void setMixer(Mixer* m) { mixer_ = m; }
  // City screen (SEL_DEP.DLG over the rendered 3D city). The platform supplies the renderer.
  std::function<void(int city, std::vector<uint16_t>& fb, std::vector<uint8_t>& ids)> renderCity;
  // loading screen (FUN_00474b00): the real terrain/city load (FUN_00530f60) - the platform builds the world here
  std::function<void()> preloadWorld;
  void enterCity(int worldCityIndex);
  // shipyard 3D preview of the selected class (widget 1, FUN_00490fa0 window; World::renderModelPreview)
  std::function<void(const std::string& model, double ms, int w, int h, std::vector<uint16_t>& px)> renderModel;
  // escape capsule arrives (Player+0x388): home city, straight into the shipyard (FUN_004ca3f0 capsule mode)
  void enterCapsuleHome();
  // demo (DAT_0063971c == 4): FUN_004bb610 after the 20 s of the capsule -> FUN_005330f0 + FUN_00532b90 (asm 0x532c55..):
  // without a home (+0x3C1 == 0) FUN_004bfe90(+0x3CE) (ban bit of that city cleared, credits -10000) and FUN_004bff00
  // (+0x3CE) joins it again; start equipment FUN_004169f0(+0x3C1, -1), +0x350 = 0, salary FUN_004c46c0. The SARAC
  // itself is placed by World::reviveDemo (A225)
  void reviveDemo();
  void openDepartment(const std::string& dlg) { departmentDlg_ = dlg; enter(State::Department); }
  // outpost docking (FUN_00472530 -> Player+0x3CD; modes 0x202 warehouse FUN_00477430 / 0x402 dry dock FUN_00477610
  // with the class ShopDialog / RepairDialog): kind 1 supply shop -> warehouse, 2 repair / 3 upgrade -> dry dock
  // (**assumption** A99); owner = SEL_CITY id of the control boxes (prices like in that city)
  void enterOutpost(int index, int kind, int ownerSelId);
  int currentOutpost = -1;
  std::string navHeightText_ = "10";
  int navHeightValue_ = 10;  // DAT_00643210: parsed height (m) used by the info lines and "Ok"
  // DLG\NAVIG\var_dlg.dlg (FUN_004d96e0 -> handler FUN_004d7560): message / question over the navigation screen;
  // code = DAT_00642f20 (first text widget), arg = DAT_00642dc4 (appended to the text widget of the code)
  struct NavMsg { int code = 0; std::string arg; DialogView view; };
  std::unique_ptr<NavMsg> navMsg_;
  int navMsgPressed_ = -1;
  void openNavMsg(int code, const std::string& arg);
  void closeNavMsg(int id);        // DAT_0062009c = pressed button (6 Ok, 11 Abbrechen, 0 other)
  void commitNavHeight(int key);   // TELEPORT / AUTOPILO case 0x25 (end of editing: 13 Return, 0 focus lost, 27 Esc)
  // AUTOPILO.DLG state (FUN_004d97d0): DAT_0064328c camera-list view, DAT_00643298 point chosen in this screen,
  // DAT_006432a4 / DAT_006431fc depth / city question already answered, DAT_006432ac height at the opening (-1 none),
  // DAT_006432b8 last chosen photo (1-based, kept between openings), DAT_00643280..88 point at the opening
  bool navListView_ = false, navNewPoint_ = false, navAskedDepth_ = false, navAskedCity_ = false;
  int navHeightAtOpen_ = -1, navPhotoIdx_ = 0;
  float navX0_ = 0, navZ0_ = 0;
  void setNavListView(bool on);   // FUN_004daf70 (button 8 "Kameraliste An/Aus")
  void refreshAutopilotInfo();    // FUN_004d8940 + FUN_004d8e80: lines 29..33
  void navDepthLines();           // FUN_004d8940: 30 depth, 29 height (list view / camera)
  void autopilotOk();             // FUN_004d97d0 case 0x1D button 6
  bool leaveOutpostRequested = false;
  int currentCity = -1;              // World city index (0 Gabriel, 1 Janus, 2 Demeter, 3 Passage)
  bool leaveCityRequested = false;   // set when the player clicks the dock (ids 1..10)
  // refinery screen (GS_MODE_DOCKINGREFINERY 0x10002): own refinery -> owner dialog (FUN_004faa50), else customer
  // dialog (FUN_0050c9c0). Own: hub OWNERBOR.DLG with the sub screens raw goods / factory / storage
  // (game/refinery_ui.h); customer screen: only name, level, credits and owner lines (docs/gameplay/13_refineries.md)
  struct RefineryInfo {
    int index = -1; std::string name; int level = 0; bool own = false; std::string owner, city;
    int builtLevel = 0;  // FUN_00516ce0(0); `level` = effective level FUN_00516ce0(1)
    std::vector<int> unitLevels;  // control unit levels placed (box places)
    std::vector<int> unitDamage;  // per entry of unitLevels: damage points (+0x38 / 10000, max 250)
    std::vector<int> towers;      // per torpedo platform: 1 = tower present
    std::vector<int> towerDamage; // per torpedo platform: damage points (+0x38 / 10000, max 150)
    // map screen refmap.dlg (FUN_0050ecc0): refinery (+0x10/+0x14), player, per city in SEL_CITY order 1..4 the
    // rectangle corner (city +0/+4, distance in 0xD) and the map pixel (city +0x10/+0x14 = CI$ MAPX/MAPZ, marker 0xF)
    float x = 0, z = 0, playerX = 0, playerZ = 0;
    std::array<std::array<float, 2>, 4> cities{};
    std::array<std::array<int, 2>, 4> cityMap{};
    bool showPlayer = true;  // DAT_005dbd44 == 0 (docked view)
    bool sellable = false;   // FUN_00517bb0 (sale to the home city, OWNERBOR 665)
    int cityPrice = 0;       // FUN_00517c00
  };
  // hub buttons 194..197: tower repair (FUN_004faa50 -> FUN_005161d0 price, FUN_005162a0); the world applies it
  std::function<void(int refinery, int tower)> repairTowerInWorld;
  std::function<bool(int city)> playerAtWar;  // Player_AtWarWith FUN_004c3760 (SEL_CITY id, World::atWar)
  std::function<void(int refinery, int level)> repairUnitInWorld;
  std::function<void(int refinery)> sellRefineryInWorld;
  // FUN_00517ce0 for the player: credits, money record 249, ownership 3, world (hub question and sea question)
  void sellRefinery(int index, int price);
  // refinery account (OWNERBOR 492 input of the new total, 493 the account, 490 the credits; FUN_004faa50
  // event 0x25 on 0x1EC: texts 592 / 369 / 370 / 371 / 372, OK (event 0x2E): offline booked at once, online 0x5B with
  // the change and the credits difference held (DAT_006435ac) until the answer: 0x5B (FUN_004a7280, kind 1: credits +=
  // held) / 0x5C (FUN_004a72f0, text 359) / 10 s without an answer (text 290)
  std::vector<std::pair<int, int>> refineryAccountOut;  // (refinery, change) for the server (0x5B)
  // customer visit (0x79, refinery / docked), stock request (0x4C), price regulators (0x5D) and goods
  // actions (0x77 / 0x76) for the server; its stock (0x4D / 0x48) and sell info (0x5E)
  std::vector<std::pair<int, bool>> refineryVisits;
  std::vector<int> stockRequests;
  std::vector<std::pair<int, std::array<int, 4>>> regulatorsOut;
  struct GoodsOut { int refinery = 0; RefineryScreens::GoodsOp op; };
  std::vector<GoodsOut> goodsOut;
  void stockReceived(int refinery, const std::array<int, 4>& regulators, const std::vector<std::pair<int, int>>& goods);
  void sellInfoReceived(int refinery, bool cityOwned, long account, int total, const std::array<int, 4>& regulators);
  // 0x83 upgrade prices - own refinery (+0x128..) or the visited one (FUN_004a82e0 -> +0x148)
  void upgradePricesReceived(int refinery, const std::array<int, 6>& prices, bool own);
  std::vector<std::pair<int, std::array<int, 6>>> upgradePricesOut;  // 0x83 FUN_004ad600 to send
  void commitUpgradePrice();
  // the factory of the owner (0x84) and the pieces for sale (0x86); queue (0x82) and licences (0x88) out
  void factoryReceived(int refinery, bool autoProduction, const std::array<int, 4>& points,
                       const std::vector<RefineryOrder>& queue, const std::vector<RefineryOrder>& produced);
  void foreignProducedReceived(int refinery, const std::vector<RefineryOrder>& produced);
  // docked at a refinery (0x10002, FUN_004789a0 / FUN_00478b80). Online at another owner's refinery the
  // customer screen waits for the server's answer to the visit (DAT_006427fc, set by 0x86 FUN_004a8640): false =
  // keep waiting at sea (the first call sends 0x79 like FUN_004ad310); offline or own refinery = at once
  bool refineryDockReady(const RefineryInfo& r);
  int refineryWaiting() const { return customerWait_; }  // refinery of a pending customer visit, else -1
  void refineryDockAbandoned();  // the SARAC left the gate before the answer: 0x79 byte 4 = 0
  std::vector<std::pair<int, std::vector<RefineryOrder>>> queueOut;
  std::vector<std::pair<int, int>> licenceOut;  // {bits, SEL_CITY where they were bought}
  // A258: online the account is the server's - each purchase goes to the server with the state before it
  // (kind 1 dock repair, 2 repair all, 3 upgrade, 4 shipyard, 5 teleporter; see net::Purchase)
  struct PurchaseOut {
    int kind = 0, city = 0, slot = -1, level = 0, x = 0, z = 0;
    inv::Items items;
    inv::Ship ship;
    int credits = 0, shipClass = 0;
  };
  std::vector<PurchaseOut> purchaseOut;
  // 0x25 kind 1 (FUN_004ac6e0): {amount, receiver}; the account changes with the server's answer (transferResult)
  std::vector<std::pair<int, std::string>> transferOut;
  void transferResult(int result, int amount, const std::string& name);
  void setLicences(int bits) { licences_ = bits & 0x3F; }
  int licences() const { return licences_; }
  // owner actions for the server - {refinery, 0 sale to the city (0x80) / 1 automatic transport (0x7D),
  // value}; mailbox request (0x62) / line (0x61) / report (0x97 + 0x96)
  struct RefineryAction { int refinery = 0, action = 0, value = 0; };
  std::vector<RefineryAction> refineryActions;
  std::vector<int> mailboxRequests;
  std::vector<std::pair<int, std::string>> mailboxPosts;
  struct MailboxReport { int refinery = 0; std::string subject; std::vector<int64_t> times; };
  std::vector<MailboxReport> mailboxReports;
  struct MailLine { int64_t time = 0; std::string name, text; };
  void mailboxReceived(int refinery, const std::vector<MailLine>& lines);  // 0x63 FUN_004a7500 -> FUN_00503310
  void refinerySold(int refinery);  // online: the server gave the refinery to the city (0x4E)
  void refineryAccountAnswer(int refinery, bool done, int amount);
  void refreshRefinery();  // the server changed the shown refinery: refill the hub
  bool refineryAccountWaiting() const { return refAccWaitMs_ != 0; }
  // navigation map markers (World::drawNavMap): fb, map origin, mode 0 PHOTO / 1 AUTOPILO-TELEPORT / 2 GO_DORM
  std::function<void(uint16_t* fb, int ox, int oy, int mode, int selCamera, bool navSet, float navX, float navZ)> navMarkers;  // FUN_00517ce0 in the world (owner -> home city)
  std::string repairTower(int tower);
  std::string repairUnit(int level);  // OWNERBOR 189..193 (FUN_004faa50 -> FUN_00514c60/FUN_00514b80/FUN_00514ca0)
  int towerRepairRate() const;
  int unitRepairRate(int level) const;
  int priceRegs_[4] = {0, 0, 0, 0};  // DAT_00643534 (OWNERBOR price regulators, -100..999 %, global)
  void enterRefinery(const RefineryInfo& r);
  // O at sea (FUN_00460350 -> mode 0x20000002 -> FUN_004776d0): the owner hub DLG\MANPL\OWNBOR_1.DLG (handler React9
  // FUN_00501220 = FUN_004faa50 + list 660 "Deine Raffinerien" of the own refineries, FUN_00501140; 216 / 217 move the
  // cursor, event 0x26 switches the refinery). Exit 207 returns to the sea without undocking (FUN_004777b0).
  std::function<RefineryInfo(int)> refineryInfoFor;
  void openRefineryRemote(const std::vector<int>& own);
  bool refineryRemote() const { return refRemote_; }
  // F11 in a cargo screen (event 0x16, key -0x57): description of the selected object on / off
  void describeKey();
  // dialogs at sea with the mini sonar 399 and the PROXI lamp 398 (FUN_004447f0 / event 0x13 DAT_00620154): the
  // navigation screens, the cargo and money screens and the refinery screens
  // FUN_004e8ad0 0xD at sea also puts up the mini sonar 399 (FUN_004447f0) and the proximity lamp 398
  // A319: the dialog's background is the rendered city (the platform shows it at the screen's size); its picture
  // (640x480, as drawn under the dialog) and a new rendering after a size change
  bool cityBackdrop() const { return view_ && !cityBg_.empty() && view_->externalBackground == &cityBg_; }
  const std::vector<uint16_t>& cityBackground() const { return cityBg_; }
  void refreshCityBg();
  // A320: a login screen with the still DLG\podlo; setLoginScene puts a 640x480 picture in its place (null: the
  // still again) - the platform's live scene at other screen sizes
  bool loginBackdrop() const;
  void setLoginScene(const std::vector<uint16_t>* px);
  bool seaWidgets() const {
    return state_ == State::Refinery || state_ == State::Navigation ||
           (state_ == State::RadioScreen && !radioLink_.inCity) || seaCargo_;
  }
  bool sonarWidget(int& x, int& y, int& w, int& h);  // 399 inner area, false if the dialog has none
  void setProxiLamp(bool on);                        // 398 +0x34 (FUN_00445120)
  bool describing() const { return describe_; }
  // map screen DLG\NAVIG\AUTOPILO.DLG (key M, mode 0x12 -> FUN_00479950 / FUN_004d97d0): game map 450x450 at (0,15)
  // (bitmap 97), click = navigation point, 26 height input (m), 6 "Ok" -> autopilot on, 11 "Abbrechen" back.
  struct NavInfo { float playerX = 0, playerZ = 0, navX = 0, navZ = 0; bool navSet = false; int height = 10;
                   bool teleport = false;   // teleport: TELEPORT.DLG (mode 0x22, FUN_004db770)
                   bool camera = false;     // PHOTO.DLG (modes 0x42 new camera / 0x82 camera screen, FUN_004d60b0)
                   bool newCamera = false;  // 0x42: focus on the name field 32
                   bool dormant = false;    // GO_DORM.DLG (mode 0x802, FUN_004d6e30)
                   bool tooDeep = false;    // dormant: warning 29..34 instead of the question 20/21
                   std::vector<Player::Camera> cameras;
                   float playerY = 0, sea = 0;                     // teleport checks (terrain +0x5C)
                   // world extent DAT_00644f7c / DAT_006494c0 (width / depth << cell shift) for the torus wrap
                   // FUN_004c47c0 / FUN_004c4840; 1024 cells of 4096
                   int worldW = 1024 * 4096, worldD = 1024 * 4096;
                   std::function<float(float, float)> ground;    // ground height at a world position
                   // AUTOPILO (FUN_004d97d0) player state at the opening: autopilot +0x30C (DAT_006431e8), phase
                   // +0x310, forward row x/z +0x80/+0x88 (1024 long), speed +0x154 != 0, FUN_004bc370(+0x230) and
                   // FUN_004bc370(+0x15C) (cm/s, __ftol), silent running +0x270
                   // the player's point +0x308 / +0x314..+0x31C (case 0xD reads it at every opening)
                   bool worldNavSet = false; float worldNavX = 0, worldNavZ = 0; int worldHeight = 10;
                   bool autopilotOn = false; int apPhase = 0; int fwdX = 0, fwdZ = 1024; bool moving = false;
                   int vFull = 0, vThrottle = 0; int throttle = 0; bool silent = false;
                   // city rectangles DAT_00639700 (corner x/z +0/+4, width/depth +8/+0xC, name +0x120)
                   struct CityRect { int x = 0, z = 0, w = 0, d = 0; std::string name; };
                   std::vector<CityRect> cityRects; };
  void openNavigation(const NavInfo& n);
  using TeleportLine = sarac::TeleportLine;
  TeleportLine teleportLine(int heightM) const;  // FUN_004d9390 values (integer, like the original)
  // modal OK box FUN_004357a0 (ECX font 13, EDX darkening 100 = black, vpad 20 / hpad 25, red text (255,0,0), green
  // 1-px frame (0,200,0), button DLG\G_OK): sized to the text lines (split at '\n', no wrapping) and centred in the
  // caller's area (refinery (26,38,410,290), shop / dry dock / shipyard (66,28,310,280), city (20,100,600,280),
  // navigation (70,100,370,275), chat (70,170,370,275)); closed by the button, Return or Esc.
  void showOkBox(const std::string& text) { okBox_ = text; question_ = nullptr; boxKind_ = BoxKind::Ok; }
  // the same box with a second button DLG\G_CANC 30 px to the right (e.g. refinery sale 574, FUN_004faa50)
  void showOkCancel(const std::string& text, std::function<void(bool)> onAnswer) {
    okBox_ = text; question_ = std::move(onAnswer); boxKind_ = BoxKind::OkCancel;
  }
  // Options (main menu "Optionen" 3 -> OPTIONS.DLG FUN_004d0b10: 1 PERIPH.DLG, 2 MUS_SOU.DLG FUN_004ccd80, 3 GRAPHIC.DLG
  // FUN_004ce070, 50 back). Sound page: check boxes 17/34/51 (sound / music / master on, DAT_0060f2a9/ad/b1), bars of
  // 16 buttons 18..33 / 35..50 / 52..67 (levels DAT_0060f2b5/b9/bd = id - 17/34/51), BAR0 empty, BAR1 on, BAR2 off
  // (FUN_004cd300); 81 Ok, 82 Abbrechen. Stored like the original in sarac.cfh (FUN_00427390 / FUN_004274b0: the
  // 0x9B bytes from DAT_0060f288, defaults FUN_004271c0: levels 12/12/12, everything on), here in <saveDir>.
  // sound page MUS_SOU.DLG (FUN_004ccd80); filter = combo 16 "Klangeinstellung" DAT_0060f2a8 (+0x20 byte of sarac.cfh,
  // 0 Alle / 1 Wichtig / 2 Warnung, Mixer::passes)
  struct AudioOptions { bool on[3] = {true, true, true}; int level[3] = {12, 12, 12}; int filter = 0; };
  AudioOptions audio;
  // Graphics page GRAPHIC.DLG (FUN_004ce070): 2 Detailstufe DAT_0060f28a (0 niedrig / 1 hoch, a preset: case 0x26),
  // check boxes 4/6/8/10/12 = DAT_0060f28e / 292 / 296 / 29a / 29e, 14 Mapping DAT_0060f2a2 (0 Normal / 1 2x),
  // 20 Aufloesung DAT_0060f2a6 (1 640x480, 2 640x240, 3 320x240), bar 31..35 Bildschirmgroesse DAT_0060f2a7 (only at
  // 640x480). Defaults (FUN_004271c0) = the "hoch" preset; lights, explosions, mapping and resolution are kept
  // without effect (A140).
  struct GraphicOptions {
    int detail = 1;
    bool ground = true, objects = true, lights = true, visual = true, explosions = true;
    int mapping = 0, resolution = 1, size = 5;
    std::string screen;  // A316: other screen size ("WxH" or "window"; empty = 640x480 and the stages above)
  };
  GraphicOptions graphics;
  // A316: the other screen sizes, offered in the list "Bildschirmauflösung" after the three original stages (value for
  // graphics.screen, line of the list); Ok on the graphics page hands graphics.screen to the platform to keep it
  struct ScreenChoice { std::string value, line; };
  std::vector<ScreenChoice> screenChoices;
  std::function<void(const std::string&)> onScreenSaved;
  Keymap keymap;  // key commands (DAT_005b50c8 + GAME.KBD; schemes <saveDir>/<name>.kbdv, name at sarac.cfh +0x65)
  float soundGain() const;   // sound effects: sound x master
  float musicGain() const;   // MIDI: music x master
  std::function<void(float)> onMusicVolume;  // set by the platform
  void loadOptions();
  void applyAudioSettings() { applyAudio(); }
  // KEY_SET editor: waiting for a key (FUN_0048fb90; the platform passes DIK code + Shift/Ctrl/Alt bits of key down
  // and key up - the binding is taken on the release)
  bool capturingKey() const { return keyCap_.active; }
  void captureKey(int dik, int mods);
  void captureKeyUp(int dik, int mods);
  void doubleClick(int x, int y);  // left button double click (event 8 -> LIST_BOX 0x28); else a press
  const std::string& keySchemeName() const { return keySchemeName_; }  // DAT_0060f2ed (sarac.cfh +0x65)
  int keyScheme() const { return keyScheme_; }                          // DAT_006351f4: 1 Default, > 1 file
  const std::vector<std::string>& keySchemes() const { return keySchemes_; }
  int subDialog() const { return sub_ ? sub_->kind : 0; }
  // tests: the kinds of the dialog stack beneath the top (bottom first)
  std::vector<int> debugSubsBelow() const {
    std::vector<int> k;
    for (const auto& s : subBelow_) k.push_back(s->kind);
    return k;
  }
  // F12 help (FUN_0047a500): DLG\HELP\<topic>.DLG as a dialog over the screen, its bitmap DLG\HELP\IMAGES\<topic>
  // is the screen scaled to half size (FUN_0047ad10, image FUN_00493780 under that name). helpTopic: topic of the
  // current dialog (id +0x20) or empty; openHelp false without a topic / dialog
  // Alt O at sea (FUN_004603c0 -> mode 0x1002 -> FUN_00479fe0): configuration saved (FUN_004274b0), OPTIONS.DLG;
  // "Zurück" (50) returns to the sea (FUN_0047a010: mode 0x1002 -> DAT_005dbd40 = 0, FUN_00533a50)
  void openOptionsAtSea();
  // B at sea (FUN_00460320 -> mode 0x102 -> FUN_004785b0): the CargoDialog of the ship class with the dry dock display
  // in its sea mode (FUN_004ec240); "Zurück" (240) returns to the sea (FUN_004785f0)
  void openCargoAtSea();
  void openMoneyAtSea();  // Alt M (debug, mode 0x2002 -> FUN_00478720): GMONEY.DLG straight from the sea
  // Trade with the docked partner (mode 0x4002 set by Player_DockRequested -> FUN_00478670 -> FUN_004ed820): the
  // TransferDialog of the ship class (+0x360) with the sea cargo display (DAT_006433f0 = 2). The platform links it.
  struct TradeLink {
    Trade* trade = nullptr;
    std::string partnerName;                              // PlayerInfo name of +0x294 (FUN_004ed820 0xD)
    std::function<std::vector<std::string>()> lines;      // trade room DAT_00603728 "name : text" (FUN_004ef190)
    std::function<void(const std::string&)> say;          // 400 + Return: Chat_AddMessage / 0x08 on the trade room
    std::function<void()> undock;                         // 240 / event 0x14: FUN_004bef40(0, 0) (device in)
    std::function<int64_t()> now;                         // clock of Trade::tick (DAT_00643390)
  };
  void openTradeAtSea(const TradeLink& l);
  bool tradeScreen() const { return tradeScreen_; }
  void tradeRefresh();  // FUN_004eb7f0 + FUN_004ef190; the platform calls it when the trade changes
  bool seaCargo() const { return seaCargo_; }
  void leaveSeaCargo();
  std::vector<DryDock::Dropped> takeOverboard() { auto o = std::move(dock_.overboard); dock_.overboard.clear(); return o; }
  bool optionsAtSea() const { return optionsAtSea_; }
  static constexpr int kSubHelp = 6;
  static constexpr int kSubRadioMenu = 7;  // CHAT_CHM.DLG ("Kanäle") / CHAT_PLM.DLG ("Teilnehmer"), FUN_004e3c80
  static constexpr int kSubPrivWait = 8;    // CHAT_PRS.DLG (dialog 0x18, FUN_004e45a0): waiting for the party
  static constexpr int kSubPrivInvite = 9;  // CHAT_PRV.DLG (dialog 0x19, FUN_004e4c10): invitation
  static constexpr int kSubReport = 10;     // CHAT_R_S.DLG (FUN_004e5fa0, handler FUN_004e5980): "Melde Spieler"
  static constexpr int kSubReportDone = 11; // CHAT_RSS.DLG (FUN_004e54a0): "Meldung wurde übertragen"
  static constexpr int kSubPrivLeft = 12;   // CHAT_EPC.DLG (dialog 0x16, FUN_004797e0 -> FUN_004e41c0): party left
  static constexpr int kSubLogDone = 13;    // CHAT_LOS.DLG / CHAT_LOC.DLG (FUN_004e60d0, handler FUN_004e6030)
  const PlayerReport& debugReport() const { return report_; }
  void reportRowClick(int line);  // FUN_004e5980 0x26 / 0x28 on list box 1 row (tests)
  int debugReportLines() const { return int(reportLines_.size()); }
  void debugMenuChoice(int line) { if (sub_ && sub_->kind == kSubRadioMenu) closeSub(line); }  // tests: menu row
  std::string helpTopic() const;
  bool openHelp(const std::string& topic, const std::vector<uint16_t>& screen);
  bool helpOpen() const { return sub_ && sub_->kind == kSubHelp; }
  void closeHelp() { if (helpOpen()) closeSub(0); }
  void drawSub(Framebuffer& fb);  // the sub dialog alone (help over the world)
  int debugKeyRow(int row) const { return row >= 0 && row < int(keyRows_.size()) ? keyRows_[size_t(row)] : -1; }  // tests: 1 NEW_KEY, 3 BUG_KEY, 4 SCH_EXI
  std::string debugSubText(int id) const {
    return sub_ && sub_->view.textOverride.count(id) ? sub_->view.textOverride.at(id) : std::string();
  }
  void subClickId(int id) { if (sub_) subButton(id); }  // tests: a button of the sub dialog
  // tests: screen point inside cell (row on screen, 1-based column) of a text box, from its tab stops and row pitch
  bool debugListCell(int id, int row, int col, int& x, int& y) {
    if (!view_) return false;
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == id && w.tag == 'i') {
        const Font* f = ui_.fontId(w.fontHeight ? w.fontHeight : 13);
        int rx, ry, rw, rh;
        if (!f || !debugWidgetRect(id, rx, ry, rw, rh)) return false;
        const int sp = Ui::textBoxSpacing(w), tab = w.fields.size() > size_t(16 + col) ? w.fields[size_t(16 + col)] : 0;
        x = rx + tab + 4;
        y = ry + sp + row * (f->height + sp) + f->height / 2;
        return true;
      }
    return false;
  }
  bool saveOptions() const;
  void reloadSchemeName();  // PERIPH Abbrechen: the scheme name of sarac.cfh again (FUN_00427390(1))
  void toggleDetail();     // Shift+F1 / dialog: presets (FUN_004606b0)
  void setDetail(int d);   // dialog case 0x26 (combo 2): detail = line != "niedrig", then the preset
  void lowerResolution();  // Shift+F8 (FUN_00530570)
  const std::string& okBox() const { return okBox_; }
  // Yes/no box FUN_004351c0 as called by FUN_004c87c0 (font 22, darkening 15, text (16,252,220), 3D frame, text
  // buttons "Ja" 30 / "Nein" 31 of 80 x 1.5 font heights, centred on the screen). The answer goes to the callback
  // (Return = Ja, Esc = Nein).
  // Other callers pass their own font / darkening (EDX, also for the buttons) / button width, e.g. "Verlasse Spiel"
  // in the city (FUN_004c8a30 event 0x1D: font 22, darkening 100, buttons 100).
  // FUN_004351c0 parameters: font (ECX), darkening (EDX, also of the buttons), button width, vertical / horizontal
  // padding (1st / 2nd), text colour (3rd), 3D frame (4th != 0)
  struct QuestionStyle {
    int font, dark, buttonW, vpad = 20, hpad = 25;
    uint16_t colour = 0x17FB;  // (16, 252, 220)
    bool frame = true;
    int buttons = 2, text1 = 30, text2 = 31;  // one button "O.K." 84: calibration failed (FUN_0040d3c0..)
  };
  void showQuestion(const std::string& text, std::function<void(bool)> onAnswer, QuestionStyle style) {
    okBox_ = text; question_ = std::move(onAnswer); boxKind_ = BoxKind::YesNo; qStyle_ = style;
  }
  void showQuestion(const std::string& text, std::function<void(bool)> onAnswer) {
    showQuestion(text, std::move(onAnswer), QuestionStyle{22, 15, 0x50});
  }
  bool questionOpen() const { return !okBox_.empty() && bool(question_); }
  // tests: geometry of the open box (x, y, w, h, first button x, button y, button w, button h, second button x)
  std::array<int, 9> debugBox() { const BoxLayout b = boxLayout(); return {b.x, b.y, b.w, b.h, b.bx[0], b.by, b.bw[0], b.bh, b.bx[1]}; }
  void answerQuestion(bool yes);
  // City entry FUN_00471e40: foreign city (not the home city, no beacon of it carried, FUN_004bfc60):
  //   homeless (+0x3C1 0 or > 4): not banned -> ASK2JOIN.DLG (FUN_00476fd0), banned and >= 10000 credits -> ASK2PAY
  //   member of another city: banned from this one (+0x3CF bit) and >= 10000 credits -> ASK2PAY.DLG (FUN_00476f50)
  //   otherwise SEL_DEP (FUN_00477040): banned (or at war) without a beacon -> DAT_00642f20 = 3: only the dock works,
  //   label 60 "Du mußt die Stadt sofort verlassen!" shown.
  // ASK2PAY 12 "Zahle": FUN_004bfe90 (bit cleared, credits - 10000), entry again; 13 "Verlasse Stadt": FUN_00472180.
  // ASK2JOIN 12 "Wähle Stadt aus": FUN_004bff00 (+0x3C1 = +0x3CE = city); 13 "Betrete Stadt": SEL_DEP.
  bool cityLocked() const { return cityLocked_; }
  void tryLeaveCity();               // dock click: FUN_004c87c0 checks (Ja/Nein boxes), then back to the sea
  void pressButton(int id) { onButton(id); }  // tests
  // FUN_004bfd10: home city lost (+0x3CF |= bit, +0x3CE = home, +0x3C1 = 0), message 110 + city name
  void expel();
  std::string lastMessage;           // last log line (FUN_0041c740 / FUN_0043a880), e.g. the expulsion
  const PrizeTable& prizes() const { return prizes_; }
  bool teleportConfirmed = false;      // "Ok" in TELEPORT.DLG with enough credits and height >= 4 m
  bool dormantConfirmed = false;       // "Ok" in GO_DORM.DLG
  // dormant countdown finished: store the position at sea, save, back to the main menu
  void endSessionDormant(float x, float y, float z, float yaw, bool deep);
  bool resumeAtSea = false;            // set when a dormant save was loaded (the platform places the sub)
  // camera requests for the platform (World::addCamera / deleteCamera / viewCamera)
  std::string cameraAddName;
  bool cameraAddRequested = false;
  std::vector<std::pair<int, int>> transportGoods;  // the contents copy for that ship (FUN_00517ac0)
  std::pair<int, int> transportRequest{-1, 0};  // refinery index, SEL_CITY 1..4 (callTransport -> World::startTransport)
  // online: {refinery, SEL_CITY 1..4} for 0x6D FUN_004ad1a0 (FUN_00552c80); the server takes the stock and
  // the price, its 0x6A starts the ship
  std::vector<std::pair<int, int>> transportCalls;
  int cameraDeleteRequested = -1, cameraViewRequested = -1;
  int selectedCamera = -1;
  void setCameras(const std::vector<Player::Camera>& c);  // after add/delete: refresh the list (21 / 35 / 34)
  NavInfo nav;
  bool navConfirmed = false;          // "Ok": the platform passes nav to World::setNavPoint
  static void mapToWorld(int px, int py, float& x, float& z);  // map pixel (0..449) -> world (cm)
  static void worldToMap(float x, float z, int& px, int& py);
  RefineryInfo refinery;
  bool leaveRefineryRequested = false;
  RefineryScreens::Screen refineryScreen() const { return refUi_.screen(); }
  void openRefineryScreen(RefineryScreens::Screen s);  // own refinery: switch sub screen (tests)
  // hub 198..201 (FUN_004faa50): call a transporter from SEL_CITY id 1..4 to the own refinery (FUN_00552c80)
  std::string callTransport(int city);
  Player player;
  // members per city 1..4 from the server (original 0x0E -> city +0x164; 0 offline) and the cities the
  // agent joined (State_SelectCityDone / ASK2JOIN) for the server (exit code 3, the original server)
  int cityMembers[5] = {0, 0, 0, 0, 0};
  std::vector<int> cityJoins;
  // trades with the city shop for the server (original 0x20); collected only while `online`
  bool online = false;
  struct CityTrade { int city = 0; Shop::CityTradeOut t; int outpost = 0; };  // outpost: Player +0x3CD (index + 1)
  std::vector<CityTrade> cityTrades;
  // online Salary_Pay FUN_004c4590 asks the server (0x92 FUN_004ad900) instead of paying itself; the hours
  // are sent by the platform (net::SalaryRequest)
  std::vector<uint32_t> salaryRequests;
  // credits from the server: source 0x25 (FUN_004a49a0, kind 5 = salary) or 0xA5 (FUN_004a8e70, offline money)
  void moneyReceived(int source, int kind, int amount, int64_t time, const std::string& name);
  // per ship class (PLAYER.GX$ ShopDialog / RepairDialog)
  std::string shopDialog() const;
  std::string repairDialog() const;
  std::string departmentFile() const;  // pirate variants in the cities 5 / 6
  std::string cityNameBySel(int sel) const;  // SEL_CITY id 1..6 -> city +0x120
  const std::vector<ShipClass>& shipClasses() const { return classes_; }
  void newPlayer();                  // fresh player: class 0, devices with its HitPointsFactor, start tanks
  void newAgent();                   // new agent of a game: newPlayer with Cargo_StartEquipment FUN_004169f0(1)
  void loadShip();                   // (re)build player.ship for player.shipClass
  bool inHomeCity() const;
  bool shipyardHere() const;
  // FUN_004c8a30 event 0x1A: the mask regions of DAT_005c9b24 (gated by the price table)
  static bool cityRegionListed(int id);
  void installStartTanks();          // old saves without tanks: one main oxygen balloon + main power storage (A72)
  void startEquipment();             // Cargo_StartEquipment FUN_004169f0(1) for the current mode           // FUN_004c8a30: the shipyard (regions 41..50) only opens in the home city
  // Savegames: directory set by the platform (SDL_GetPrefPath); empty = no saving.
  std::filesystem::path saveDir;
  bool save() const;                 // writes the current agent (called on city/department changes)
  bool returningAgent = false;       // a save existed for the entered name
  int debugMaskAt(int x, int y) { return view_ ? ui_.maskAt(*view_, x, y) : 0; }  // tests
  std::string debugBackground() const { return view_ ? view_->dlg.background : std::string(); }
  int debugHitAt(int x, int y) { return view_ ? ui_.hitTest(*view_, x, y) : -1; }
  std::optional<Ui::ScrollBar> debugScrollBar(int id) { return view_ ? ui_.scrollBar(*view_, id) : std::nullopt; }
  std::string debugWidgetIcon(int id) const {
    if (!view_) return "";
    auto it = view_->widgetIcons.find(id);
    return it == view_->widgetIcons.end() ? "" : it->second;
  }
  bool debugChecked(int id) const { return view_ && view_->checks.count(id) && view_->checks.at(id); }  // tests
  bool debugDisabled(int id) const { return view_ && view_->disabled.count(id); }
  int debugFocus() const { return view_ ? view_->focusInput : -1; }                       // tests
  bool debugWidgetRect(int id, int& x, int& y, int& w, int& h) {  // tests: screen rectangle of a dialog widget
    if (!view_) return false;
    for (const Widget& wd : view_->dlg.widgets)
      if (wd.id == id) {
        const Ui::Rect r = ui_.widgetRect(*view_, wd);  // x -1 = centred
        x = r.x; y = r.y; w = r.w; h = r.h;
        return true;
      }
    return false;
  }
  bool debugLicenceOpen() const { return bool(licence_); }
  bool debugViewShown(int id) const { return view_ && !view_->hidden.count(id); }
  int debugTextColor(int id) const { return view_ && view_->textColor.count(id) ? view_->textColor.at(id) : -1; }
  int debugTextBg(int id) const { return view_ && view_->textBg.count(id) ? view_->textBg.at(id) : -1; }
  bool debugSubOverOk() const { return sub_ && sub_->overOk; }
  int debugLineHighlight(int id) const {  // tests: the selected row of a list (+0x88 - 1, -1 = none)
    return view_ && view_->lineHighlight.count(id) ? view_->lineHighlight.at(id) : -1;
  }
  int debugLicences() const { return licences_; }
  int debugLicenceHit(int x, int y) { return licence_ ? ui_.hitTest(*licence_, x, y) : -1; }
  bool debugLicenceShown(int id) const { return licence_ && !licence_->hidden.count(id); }
  int debugLicencePrice(int level) const { return licencePrice(level); }
  int debugNavMsg() const { return navMsg_ ? navMsg_->code : 0; }  // tests: open var_dlg code
  std::string debugNavMsgText(int id) const {
    if (!navMsg_ || navMsg_->view.hidden.count(id)) return "";
    auto it = navMsg_->view.textOverride.find(id);
    if (it != navMsg_->view.textOverride.end()) return it->second;
    for (const Widget& w : navMsg_->view.dlg.widgets)
      if (w.id == id && !w.texts.empty()) return w.texts[0];
    return "";
  }
  std::vector<std::string> debugLines(int id) const {
    if (!view_) return {};
    auto it = view_->linesOverride.find(id);
    return it == view_->linesOverride.end() ? std::vector<std::string>{} : it->second;
  }
  bool debugHidden(int id) const { return view_ && view_->hidden.count(id) != 0; }  // tests: widget hidden
  int debugLineScroll(int id) const {  // tests: first shown row of a list (+0x78)
    if (!view_) return -1;
    auto it = view_->lineScroll.find(id);
    return it == view_->lineScroll.end() ? 0 : it->second;
  }
  void debugSetLineScroll(int id, int top) { if (view_) view_->lineScroll[id] = top; }  // tests: the reader scrolls
  int debugSubKind(int* x = nullptr, int* y = nullptr) const {  // tests: open sub dialog (kind, position), 0 = none
    if (!sub_) return 0;
    if (x) *x = sub_->view.dlg.x;
    if (y) *y = sub_->view.dlg.y;
    return sub_->kind;
  }
  int debugSubLineAt(int x, int y) { return sub_ ? ui_.textBoxLineAt(sub_->view, 1, x, y) : -1; }
  bool debugSubWidget(int id, int& x, int& y) const {  // tests: screen position of a widget of the sub dialog
    if (!sub_) return false;
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == id) { x = sub_->view.dlg.x + w.x; y = sub_->view.dlg.y + w.y; return true; }
    return false;
  }
  void debugOpenReport(int station) { openReport(station); }  // tests: FUN_004e5fa0 for this station
  std::string debugImageOverride(int id) const {  // tests: picture of a GRAPH_BUTTON state (e.g. switch 80)
    return view_ && view_->imageOverride.count(id) ? view_->imageOverride.at(id) : std::string();
  }
  int debugLineAt(int id, int x, int y) { return view_ ? ui_.textBoxLineAt(*view_, id, x, y) : -1; }
  int debugLineColor(int id, int line) const {  // tests: colour of a text box row (-1 = list colour)
    if (!view_) return -1;
    auto it = view_->lineColor.find(id);
    if (it == view_->lineColor.end()) return -1;
    auto l = it->second.find(line);
    return l == it->second.end() ? -1 : l->second;
  }
  std::string debugText(int id) const {  // tests: overridden widget text
    if (!view_) return "";
    auto it = view_->textOverride.find(id);
    return it == view_->textOverride.end() ? "" : it->second;
  }
  const ShipYard& shipyard() const { return yard_; }
  const DryDock& dryDock() const { return dock_; }
  const AgentMeet& agentMeet() const { return meet_; }
  const Catalog& catalog() const { return catalog_; }
  void rightClick() { if (state_ == State::Department) leaveDepartment(); }
  void leaveDepartment();

  // Results of the front end (consumed by the game later)
  std::string playerName = "Agent";
  GameMode mode = GameMode::Full;
  int homeCity = -1;                  // 1..4: Passage, Gabriel, Janus, Demeter (SEL_CITY ids)

 private:
  Player beforePlayer_;  // the player before a dock / shipyard click (online purchases)
  void enter(State s);
  // the larger screens of enter()
  void openRadioDialog();
  void openDepartmentDialog();
  void openRefineryDialog();
  void openNavigationDialog();
  void openOptionsDialog();
  bool openDialog(const char* name);
  void onButton(int id);
  // the larger screens of onButton()
  void radioButton(int id);
  void cityButton(int id);
  void optionsButton(int id);
  void navigationButton(int id);
  void refineryButton(int id);
  void showPage(int firstId, int count);

  const Vfs& vfs_;
  std::vector<int16_t> cosTable_;  // EXE 0x5C7B04 (refinery map ellipse FUN_0047e6b0)
  Ui ui_;
  State state_ = State::Intro;
  std::unique_ptr<DialogView> view_;
  std::string error_;
  uint32_t now_ = 0, stateStart_ = 0;
  // held part of a text box scroller (FUN_0055f990): arrows step at once and on every timer tick (+0x30 ms), the
  // track pages on the ticks, the slider is dragged (+0x78, old value +0x60)
  struct ScrollHold { int id = 0, part = 0, oldVal = 0; uint32_t next = 0; } scroll_;
  DialogView* scrollView() { return sub_ ? &sub_->view : view_.get(); }  // scroll bars of the top dialog
  bool scrollPress(int x, int y);
  void scrollRelease(int x, int y);
  void scrollTick();
  int introStep_ = 0, introDone_ = 0;  // FUN_00474b00 load steps done / bar units (DAT_006397b4, total 300)
  struct SeaLoad { bool active = false; int step = 0, done = 0, text = 0, city = -1; bool deactivated = false; };
  SeaLoad seaLoad_;
  int outpostOwner_ = 0;  // SEL_CITY id of the docked outpost's owner (+8)
  void enterSea();  // enter(World) through FUN_00472180
  void startGame();  // State_MainMenuDone "Spiel": saved agent -> home city / sea, new agent -> titles
  void startCombat();     // combat games (FUN_00476000): team combat -> SEL_CITY (team), free for all -> CSARAC
  void combatToSea();     // after CSARAC: State_EnterWorldLoading FUN_00472180 with a new SARAC
  PasswordPrompt pw_;
  std::string pwText_, pwFirst_, pwOld_;
  std::optional<std::string> pwNewDone_;
  ServerPrompt sp_;
  std::optional<std::string> spDone_;
  bool favoritesChanged_ = false;
  void serverKey(int k);
  std::vector<NoteLine> loginNote_;
  std::optional<std::string> pwDone_;
  void closePassword();
  void passwordEntered();
  bool netRequest_ = false, netFailed_ = false;
  RadioLink radioLink_;
  // DAT_00603b64 && DAT_005dbd44 == 0: the jammer counts for the radio screen only at sea
  bool radioJam() const { return radioLink_.jammed && !radioLink_.inCity; }
  int radioPage_ = 30;          // DAT_00643318: 0x1E / 0x1F / 0x20
  std::string radioInput_;      // field 50
  int radioMemEdit_ = -1;       // memory number field 12..14 being edited (EDIT, 3 characters)
  std::string radioMemText_;
  int radioMenuFreq_ = -1;      // channel of the row the menu belongs to (row +0x88 of list 31)
  std::vector<int> radioChannelRows_;  // frequencies of the rows of list 31
  std::vector<int> radioPersonRows_;   // person ids of the rows of list 32
  int radioMenuPerson_ = -1;           // DAT_00643324: the person of the CHAT_PLM menu
  std::set<int> radioMenuGrey_;        // DAT_00642ee8 bits 4 / 8 / 0x10 -> menu lines 2 / 3 / 4 grey
  std::string radioSearch_;            // EDIT 60 "Suche Agenten" (32 characters)
  int radioSearchState_ = 0;           // DAT_00643320: 0 idle, -1 / -2 / -3 private chat request states, > 0 station
  int radioInvite_ = 0;                // station of an accepted invitation (FUN_004e4b00)
  int radioPrivSeen_ = 0;              // private room at the last poll (entering: DAT_00642f20 = 100 -> page 0x1E)
  void radioSearchStart();             // button 61 / Return in 60
  void radioSearchEdited();            // 0x16 / 0x32 on page 32: 61 grey and locked while 60 is empty
  void radioMemCommit(bool cancel);    // FUN_004e8ad0 0x25 on fields 11..19
  void radioMenuChoice(int line);      // FUN_004e8580 page 0x1F
  void radioPageSet(int page);  // FUN_004e7b50
  std::vector<ScoreEntry> scoreList_;  // T_LIST DAT_00642d80 in display order (List_Prepend: newest first)
  std::array<std::array<int, 3>, 4> scoreTeams_{};
  bool scoresPending_ = false, scoresRequest_ = false;
  void refreshScores();
  void drawBar(Framebuffer& fb, int textId, int done, int total);  // FUN_00471550 (-2, -1, 0 ...)
  int mx_ = 0, my_ = 0;
  int pressMask_ = 0;
  int deferredButton_ = -1;  // text / image button waiting for the release
  int boxPressed_ = -1;      // OK / yes-no box button held down (+0x34), fires on the release over it
  bool deferredShift_ = false;                 // mask region under the last press (drag source)
  int page_ = 0, pageCount_ = 0, pageFirst_ = 10;
  Mixer* mixer_ = nullptr;
  std::vector<uint16_t> cityBg_;
  std::vector<uint8_t> cityIds_;
  int cityBgCity_ = -1;                                   // the city cityBg_ shows
  const std::vector<uint16_t>* loginScene_ = nullptr;     // A320
  void renderCityBg(int c);                               // renderCity into cityBg_ / cityIds_
  std::string departmentDlg_;
  Catalog catalog_;
  std::vector<ShipClass> classes_;
  std::vector<Rank> ranks_;
  Shop shop_{catalog_, player};
  ShipYard yard_{vfs_, catalog_, player, classes_, ranks_};
  bool yardActive_ = false;
  AgentMeet meet_;
  bool meetActive_ = false;
  bool shopActive_ = false;
  RefineryScreens refUi_{catalog_, player};
  RefineryEconomy foreignEco_;
  void fillRefineryHub();
  void commitRefineryAccount();
  void fillMailbox();      // refmess.dlg (FUN_005038f0 / FUN_00503710): 501 sender, date, time, text; 411 "none"
  std::vector<MailLine> mailbox_;
  int mailboxOf_ = -1;
  std::set<size_t> mailMarked_;  // lines marked for the report (event 0x26 / 0x28 toggles)
  std::string mailText_, mailSubject_;  // EDIT 704 / 778
  int refSalePending_ = -1, refSalePrice_ = 0;
  int visitingRef_ = -1;  // customer docked (0x79 sent)
  int customerWait_ = -1;  // DAT_006427fc pending for this refinery (0x79 sent at docking, FUN_004ad310)
  bool customerReady_ = false;  // DAT_006427fc: the server answered the visit (0x5E/0x86 and 0x83 of customerWait_)
  bool customerPrices_ = false;  // 0x83 of customerWait_ arrived (part of 0x86 in the original)
  int customerProducedOf_ = -1;  // pieces for sale (0x86) received before the screen opens
  std::vector<RefineryOrder> customerProduced_;
  struct SellInfo { int refinery = -1; bool cityOwned = true; long account = 0; int total = -1; std::array<int, 4> regs{}; };
  SellInfo sellInfo_;
  std::pair<int, std::array<int, 6>> visitPrices_{-1, {}};
  void applySellInfo();
  std::string refAccText_;     // OWNERBOR 492 while typing
  long refAccPending_ = 0;     // DAT_006435ac: credits difference held until the server answers
  uint32_t refAccWaitMs_ = 0;  // DAT_006435b0 / DAT_0064356c: waiting since (0 = not waiting)
  std::string okBox_;
  std::function<void(bool)> question_;
  bool cityLocked_ = false;
  int leaveAsked_[3] = {0, 0, 0};    // DAT_00642f24 / 28 / 2C: 1 asked, 2 confirmed (FUN_004c87c0)
  bool quitAsked_ = false;           // DAT_00642f3c: "Verlasse Spiel" asked (reset when SEL_DEP opens, event 0x0D)
  QuestionStyle qStyle_{22, 15, 0x50};
  void enterSelDep();                // FUN_00477040
  enum class BoxKind { Ok, OkCancel, YesNo };
  BoxKind boxKind_ = BoxKind::Ok;
  struct BoxLayout {
    int x = 0, y = 0, w = 0, h = 0, fontH = 13, buttons = 1, bx[2] = {0, 0}, by = 0, bw[2] = {0, 0}, bh = 0;
    std::vector<std::string> lines;
  };
  BoxLayout boxLayout();  // FUN_004357a0 / FUN_004351c0 geometry of the open box
  int citySelId() const;             // SEL_CITY id of currentCity (0 = none)
 public:
  // FUN_004a45a0: new prices (FUN_004aed60 differs) -> event 0x22 to the open dialog: shop / dock prices again
  void pricesChanged();
  int currentCitySel() const { return citySelId(); }
 private:
  std::string cityName(int worldCity) const;
  void addMoneyRecord(const std::string& a, const std::string& b, int kind, int unit, int qty, int sum);
  // Upgrade licences (DAT_00643920[6], drydock 998 -> FUN_0047ae70 DLG\BUYSELL\LICENCE.DLG, handler 0x4f64f0):
  // session-only (cleared at the code name FUN_00476250 -> FUN_00516560(0), never saved offline)
  int licences_ = 0;
  std::unique_ptr<DialogView> licence_;
  void openLicence();
  void refreshLicence();
  void licenceClick(int id);
  int licencePrice(int level) const;  // FUN_004f67f0
  void paySalary();                 // FUN_004c4590
  void fillMoneyPage();             // BSMONEY list (FUN_004ef3c0)
  bool moneyClick(int id);          // FUN_004f04b0 (sea: FUN_004efc50)
  bool moneyPage() const;           // BSMONEY or GMONEY
  std::string moneyName_, moneyAmount_;  // fields 404 / 354
  std::time_t salaryBase_ = 0;      // Player +0x3E0 (0 = not at sea)
  mutable std::vector<std::string> cityNames_;
  PrizeTable prizes_;
  int optionsPage_ = 0;          // 0 OPTIONS, 1 PERIPH, 2 MUS_SOU, 3 GRAPHIC, 4 KEY_SET
  // KEY_SET.DLG editor (FUN_00462fb0): list 1 = commands with context bit 4 ("name\tkey 1\tkey 2", selectable
  // columns 2/3), combo 2 = schemes, buttons 3 Neu, 4 Lösche, 5 Widerrufe, 6 Ok, 7 Abbrechen
  std::vector<int> keyRows_;
  std::vector<std::string> keySchemes_;  // combo lines: "Default" + <saveDir>*.kbdv of version 1 (FUN_00463f90)
  int keyScheme_ = 1;                    // DAT_006351f4
  std::string keySchemeName_;            // DAT_0060f2ed
  struct KeyCap { bool active = false; int cmd = -1, col = 0, pending = 0; KeyBinding old; } keyCap_;
  bool keyNewThenCapture_ = false;       // DAT_0063521c: NEW_KEY came from a double click on Default
  int keyOther_ = -1, keyOtherCol_ = 0;  // DAT_005b615c / DAT_005b6160: the binding BUG_KEY would clear
  int lastAnswer_ = 0;                   // DAT_006200b0: 1 = the last yes/no box was answered "Ja"
  std::vector<uint16_t> keySetBg_;       // podlo + the panels of event 0x11
  // modal sub dialogs of the editor (FUN_00431040 + FUN_00434de0): NEW_KEY (1), BUG_KEY (3), SCH_EXI (4)
  // frame (event 0x11 of FUN_004e4c10 / FUN_004e41c0): left / top from widgets frameX / frameY, width of frameX, bottom of
  // frameBottom; 0 = none. openedMs: time the dialog opened (timers of the handlers)
  struct SubDialog {
    DialogView view; int kind = 0; std::string input; int pressed = -1;
    int frameX = 0, frameY = 0, frameBottom = 0;
    uint32_t openedMs = 0;
    // A237: opened while the OK box was open. The OK box (FUN_004357a0 -> FUN_00434de0) is on the same
    // dialog stack (FUN_00430f50) as the dialogs of FUN_00435070, so such a dialog stands over it
    bool overOk = false;
  };
  // FUN_00479730: the dialog area DAT_00642efc..f08 = widget 996 of the open dialog (else the dialog itself; a 1 x 1
  // rectangle keeps the previous values; no dialog: 0)
  int chatArea_[4] = {0, 0, 0, 0};
  void chatAreaUpdate();
  // event 0xD of FUN_004e4c10 / FUN_004e41c0: the block (0,0)..(right edge of widget right, bottom of widget bottom)
  // centred in the area (on the screen when it does not fit), the widgets `moved` shifted by it, `centred` texts
  // padded with spaces (FUN_00560c20)
  void placeChatBlock(DialogView& v, int right, int bottom, const std::vector<int>& moved, const std::vector<int>& centred);
  std::string centredBySpaces(const DialogView& v, int id, const std::string& text);
  bool widgetSize(const DialogView& v, int id, int& w, int& h);
  void drawSubFrame(Framebuffer& fb, const SubDialog& s);
  void drawSubOverOk(Framebuffer& fb);  // the dialogs pushed over the OK box, drawn after it
  PlayerReport report_;
  int reportRow_ = -1;  // DAT_00642ee8: the last clicked list row (-1 at the start)
  std::vector<int> reportLines_;  // list box 1 row -> report row (a message wrapped over several rows, FUN_004e5530)
  void openReport(int station);
  void reportOk();
  std::unique_ptr<SubDialog> sub_;
  // A237: the dialog stack beneath sub_ (FUN_00431040 / FUN_00435070 push, FUN_00430ef0 = the top). The
  // private chat dialogs (CHAT_PRS/PRC, CHAT_PRV, CHAT_EPC) open over an open sub dialog; when the top one ends, the
  // one beneath is the top again (subRestore). Only the top gets input; the ones beneath are drawn under it
  std::vector<std::unique_ptr<SubDialog>> subBelow_;
  void pushSub(const char* dlg, int kind);
  void subRestore();
  void endSub() { sub_.reset(); subRestore(); }  // the top dialog ends (FUN_00434de0 result), the one beneath returns
  SubDialog* findSub(int kind);  // top or beneath
  void dropSub(int kind);        // ends the dialog of this kind wherever it stands
  void drawSubDialog(Framebuffer& fb, const SubDialog& s, bool top);
  bool optionsAtSea_ = false;  // DAT_005dbd40 == 0x1002
  bool seaCargo_ = false;     // DAT_005dbd40 == 0x102
  bool tradeScreen_ = false;  // DAT_005dbd40 == 0x4002 (DAT_006433f0 = 2)
  TradeLink tradeLink_;
  std::string tradeAmount_, tradeSay_;  // fields 354 (9 characters) / 400 (chat, 0xFF)
  bool tradeClick(int id);
  // F11 descriptions (text box 765, FUN_00464ea0): DAT_006433e8 / DAT_006434c0 / DAT_006435dc .. per screen
  bool describe_ = false;
  std::vector<std::string> describeLines_;
  int describeSel_ = -2;
  int describedType() const;          // DAT_006036f8 +4 (+0x34) of the active screen, -1
  bool describe(int type);            // FUN_00464d30: false if KLPHELP has no section (or an artifact without decoder)
  void startDescribe();               // handler 0xD: shop 1001, dry dock 1002, cargo 1003
  void applyDescribe();               // FUN_004eb7f0: 765 / 601..606 / 831 / 832
  bool refRemote_ = false;            // DAT_005dbd40 == 0x20000002
  std::vector<int> refRemoteList_;    // list 660 (indices into the refinery table, own ones in table order)
  int refRemoteSel_ = 0;              // DAT_006435a4 line
  void switchRemoteRefinery(int line);
  bool ownerHubOpen() const;  // own refinery hub (docked FUN_004faa50 or O hub FUN_00501220)
  void leaveOwnerHub();       // Exit / Esc with the question 552-554 on an empty account (A178)
  std::string subName_;                  // DAT_0060f424
  void keySetOpen();
  void keySetRow(int row);               // FUN_004641a0 (0-based row)
  void keySetRows();                     // rows of FUN_00463dc0
  void keySetCombo(bool init);           // FUN_00463f90
  void keySetComboRefill();              // FUN_00464130
  void keySetButtons();                  // FUN_00464500
  void keySetLoad();                     // FUN_00463dc0
  std::filesystem::path keySchemeFile(const std::string& name) const;
  void keySetDoubleClick();              // event 0x28 of list 1
  void keySetCaptured(bool cancelled);   // FUN_00464290
  void keySetChoose(int line);           // combo 2 event 0x26
  void keySetButton(int id);             // buttons 3..7 (0x1D)
  void keySetNewName();                  // NEW_KEY result (DAT_00635220 = 1)
  void keySetOverwrite();                // SCH_EXI result 1
  bool keySetClick(int x, int y);
  bool keySetKey(int k);
  void drawKeySet(Framebuffer& fb);      // capture overlay FUN_00462a00
  void openSub(const char* dlg, int kind);
  void subButton(int id);
  void closeSub(int result);
  bool subClick(int x, int y);
  AudioOptions audioBackup_;
  // sarac.cfh image (0x9B bytes of DAT_0060f288; fields we do not use are kept as read / as FUN_004271c0 sets them)
  std::array<uint8_t, 0x9B> cfg_ = defaultConfig();
  static std::array<uint8_t, 0x9B> defaultConfig();
  GraphicOptions graphicsBackup_;
  // combo box (tag 'j', COMBO_BOX FUN_005671c0 / handler FUN_00567850): label (-1) + arrow button (-2) + list (-3).
  // Open = the list below the label, every other widget of the dialog hidden (states kept, FUN_00567760 restores).
  int comboOpen_ = 0;        // widget id of the open combo box (0 = none)
  int comboCursor_ = 0;      // list cursor (+0x88, 0-based here)
  int comboFirst_ = 0;       // first shown line of the open list (+0x78)
  DialogView comboListView(const Widget& w) const;
  static int comboRows(const Widget& w);
  void comboShowCursor(const Widget& w);
  std::set<int> comboHidden_;  // hidden widgets before opening
  // slider of the open list held (FUN_0055f990 0x1A on -3: +0x78 = 1, +0x60 = the value before the drag)
  bool comboDrag_ = false;
  int comboDragOld_ = 0;
  std::optional<Ui::ScrollBar> comboScrollBar();  // the open list's scroller
  void comboDragMove(int y);
  void comboDragRelease(int x, int y);
 public:
  int comboOpen() const { return comboOpen_; }
  void debugComboOpen(int id) { comboOpenList(id); }  // (tests) as the arrow of the combo box
  int debugComboFirst() const { return comboFirst_; }
  std::optional<Ui::ScrollBar> debugComboScrollBar() { return comboScrollBar(); }
  int comboLine(int id) const;            // the line shown in the label (FUN_00567650 at dialog start / after changes)
  void comboChoose(int id, int line);     // dialog case 0x26 with the list cursor
  // Joystick (PERIPH.DLG handler FUN_004cf520, docs/gameplay/17_input.md). Device from the platform (FUN_0048e3b0 /
  // FUN_0048d490 bits: 0x80 rudder, 0x100 throttle, 0x40 force feedback; DAT_0063a358 = a device).
  struct JoyCaps { bool present = false, rudder = false, throttle = false, ff = false; };
  JoyCaps joyCaps;
  // sarac.cfh +0x3D stick (DAT_0060f2c5), +0x41 rudder (c9), +0x45 throttle (cd), +0x49 force feedback (d1),
  // +0x4D DirectInput (d5, no check box)
  struct JoyOptions { bool stick = false, rudder = false, throttle = false, ff = false, di = false; };
  JoyOptions joyOpts;
  joy::Calib joyCalib;  // periph.cfh in saveDir (FUN_00427570 / FUN_00427660)
  joy::Raw joyRaw;      // the platform's poll of this frame (the calibration screens read it)
  void loadJoyCalib();  // FUN_00427570: a file of exactly 0x2C bytes replaces the values, else they stay
  bool saveJoyCalib() const;
  // calibration screens FUN_0040d3c0 (stick), FUN_0040d7e0 (rudder), FUN_0040db50 (throttle): 0 = none, 1..3
  int calibrating() const { return calib_.kind; }
  void calibStart(int kind);
  void calibKey(int sdlKeycode);  // FUN_0045afc0 / FUN_0048f560 (Return 0x0D, Esc 0x1B)
  void calibFrame();              // per frame: the stick steps wait for joystick buttons 1..4 (DAT_0063a7e4 & 0xF)
  void applyJoyCaps();            // FUN_004cf520 0x15 (dialog end): flags the device cannot serve are cleared
  bool comboClick(int x, int y);          // returns true when the click belonged to a combo box
  bool comboKey(int k);                   // open list: up/down cursor, Return choose, Esc close
 private:
  void comboOpenList(int id);
  void comboCloseList();
  bool graphicsClick(int x, int y);
  bool periphClick(int x, int y);  // FUN_004cf520 0x2B / 0x2C (check boxes 20 / 30 / 40 / 70)
  void periphOpen();               // FUN_004cf520 0x0D
  void periphSetButton(int id, bool on);  // calibration text button: enabled + (16,252,220), else grey (150,150,150)
  void periphCheck(int id, bool on);       // check box state
  void drawCalib(Framebuffer& fb);
  void drawNetLost(Framebuffer& fb);  // FUN_00474600 lines (A308)
  struct CalibState { int kind = 0, step = 0; bool pressed = false; };  // DAT_006030d8 = pressed
  CalibState calib_;
  JoyOptions joyBackup_;
  void drawGraphicOptions(Framebuffer& fb);
  void drawCombo(Framebuffer& fb, const Widget& w);
  void applyAudio();
  bool optionsClick(int x, int y);
  void drawOptions(Framebuffer& fb);
  void pollMessages();  // department/refinery messages -> OK box
  void refreshTeleportInfo();  // customer screen: contents of the foreign refinery (not simulated)
  RefineryScreens::Screen refScreen_ = RefineryScreens::Screen::Hub;
  DryDock dock_{catalog_, player};
  bool dockActive_ = false;
};

}  // namespace sarac
