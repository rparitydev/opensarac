// The online session of the client (docs/server.md, docs/protocol.md): connection and login from NET_ENT.DLG, the
// messages of the server into the front end and the world, the own reports back. SDL-free: the platform layer
// supplies the clock and the cockpit message window through Hooks, and the self test drives the same code against a
// server.
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "game/flow.h"
#include "game/inventory.h"
#include "game/remote.h"
#include "game/world.h"
#include "net/client.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "opensarac_version.h"

namespace sarac {

class OnlineSession {
 public:
  struct Hooks {
    std::function<int64_t()> now;  // milliseconds of a steady clock (the program: SDL_GetTicks)
    // FUN_0043a880: a line in the cockpit message window for ms milliseconds (silent: no WARNING sound)
    std::function<void(const std::string&, uint64_t, bool)> showMsg;
    // the window shows the private chat invitation (kind 4) / no longer
    std::function<void(bool)> cockpitQuestion;
    // A310: an own text (config/lang key) shown for a few seconds on any screen
    std::function<void(const std::string&)> notice;
  };

  OnlineSession(FrontEnd& front, std::unique_ptr<World>& world, Hooks hooks);
  ~OnlineSession();
  OnlineSession(const OnlineSession&) = delete;
  OnlineSession& operator=(const OnlineSession&) = delete;

  // --password-file: the password for every login of this run (A303); false with a message in err
  bool readPasswordFile(const std::string& path, std::string* err);
  // A313: the device key's file (empty: no key logins); read, or made, at the first connection
  std::filesystem::path deviceKeyFile;
  // NET_ENT.DLG opened: (re)connect with the name and game of CODENAME
  void start();
  // once per program frame while a client exists (active())
  void frame();
  // back at the login (CODENAME): leave the server, single player tables again
  void leave();
  // leave and close the transport (program end)
  void shutdown();

  bool active() const { return netC != nullptr; }
  bool online() const;
  bool entered() const { return netEntered; }  // the server's game was started for this session
  net::Client* client() { return netC.get(); }
  const net::Client* client() const { return netC.get(); }
  void send(std::vector<uint8_t> msg) {
    if (netC) netC->send(msg, net::Delivery::Reliable);
  }

  // A306: the login note for a refused version (RejectReason::Version text of the server)
  static std::vector<FrontEnd::NoteLine> versionNote(const std::string& rejectText, int ownProtocol = net::kProtocolVersion,
                                                     const std::string& ownProgram = OPENSARAC_VERSION);

  // the radio screen's link (Strg+R at sea, online also the agents' room of a city)
  void fillRadioLink(FrontEnd::RadioLink& link);
  // FrontEnd::cityRadio: online the radio screen with CHAT_CIT / CHAT_PIR, offline (false) the AgentMeet
  bool cityRadio(FrontEnd::RadioLink& link);

  // The dock of the city screen was clicked (FrontEnd::leaveCityRequested; the front end is at sea already). Online
  // (full game) the client first asks the server once for the SARACs at the city's gates (0x3D) and waits for the
  // answer 0x3E / 0x3F or kCityLeaveWaitMs (A266); then the SARAC leaves through the chosen gate (offline, in combat or
  // without an answer a random gate of all). Waiting: the frame does nothing else, the finished docking least of all.
  enum class CityExit { None, Waiting, Undocked };
  CityExit leaveCity();
  // the SARAC docked in a city (sel = SEL_CITY id 1..6): city clock for the transport ships, online 0x01 exit code 3
  // (Game_ExitWorld FUN_00472530, A276)
  void enteredCity(int sel);

  // --- shared with the program's frame (city exit, docking, refinery key) ---
  // A266: leaving a city online waits for the SARACs at its gates (0x3D -> 0x3E / 0x3F, DAT_005c6014); asked: the
  // request of this exit went out (one per exit)
  struct CityLeave {
    bool waiting = false, asked = false;
    int city = -1, sel = 0;
    uint64_t since = 0;
    std::vector<sarac::Vec3> saracs;
  };
  CityLeave cityLeave;
  int lostCount() const { return lostCount_; }  // connections that broke while playing (A308)
  int cityRequests() const { return cityRequests_; }  // 0x3D sent (tests)
  // **assumption** A266: the original waits for 0x3F without a limit (Main FUN_00471f70); OpenSARAC gives up after
  // this long (the server may refuse a request) and then picks like offline: a random gate of all
  static constexpr uint64_t kCityLeaveWaitMs = 3000;
  bool exitGateChosen = false;  // the 0x3F answer picked the exit gate (FUN_004c0e10)
  uint64_t cityStaySince = 0;   // ms when the city was entered from the sea (transport ships fly on)
  bool netPlaced = false;       // put at a city gate since the last report: reported as a jump
  // A245: key O set mode 0x20000002; FUN_004776d0 opens the refinery hub only with a valid price table and
  // otherwise stays in the mode (returns 1) until *DAT_00642824 is set or the player is destroyed (+0x190 -> mode 1)
  bool refineryKeyWait = false;
  std::pair<int, std::string> netCamName{-1, {}};  // camera name sent as refinery name (0x7C), until 0xA3

  // game types of the server (sgames): 1 team combat, 2 free for all, 10 full game
  static uint8_t netGameCode(GameMode mode) {
    return mode == GameMode::TeamCombat ? 1 : mode == GameMode::FreeForAll ? 2 : mode == GameMode::Demo ? 0 : 10;
  }

 private:
  int64_t nowMs() const;
  // the parts of frame(), in its order
  void takeEnteredPassword();
  void followConnectionState();
  void enterServerGame();
  void askCityPrices(int64_t now, bool atSea);
  void handleInbox(int64_t now, bool atSea);
  bool handleAccountMessage(net::MsgType type, const std::vector<uint8_t>& msg);
  bool handleRefineryMessage(net::MsgType type, const std::vector<uint8_t>& msg);
  bool handleSeaObjectMessage(net::MsgType type, const std::vector<uint8_t>& msg, int64_t now);
  bool handleCombatMessage(net::MsgType type, const std::vector<uint8_t>& msg, bool atSea);
  void handleChatMessage(net::MsgType type, const std::vector<uint8_t>& msg);
  void enterCombatArena();
  void sendCombatReports(uint16_t me);
  void sendMineReports();
  void sendDockAndTowReports();
  void sendPickupAndTransportReports();
  void syncRadioChannels();
  void syncTrade();
  void syncPrivateChat();
  void syncRadioPersons();
  void sendCityReports();
  void sendRefineryReports();
  void sendAnimalReports(int64_t now, uint16_t me);
  void sendEffectReports(uint16_t me);
  void sendPoliceReports(int64_t now, uint16_t me);
  void sendOutpostReports();
  void sendPurchaseReports();
  void sendRefineryOwnerReports();
  void sendScoreAndSalaryReports();
  void syncOnlineFlags();
  void sendCargoReport(int64_t now);
  void leaveSea();
  RemoteReport reportOwnState(int64_t now);
  void updateRemotes(int64_t now, const RemoteReport& own);
  int cityRequests_ = 0, lostCount_ = 0;

  FrontEnd& front_;
  std::unique_ptr<World>& world_;
  Hooks hooks_;

  std::unique_ptr<net::Transport> netT;
  std::unique_ptr<net::Client> netC;
  RemoteSubs remotes;
  bool netInit = false, netHasLast = false, netTransportsAsked = false;
  Vec3 netLastPos;
  int64_t netLastMs = 0;
  net::Client::State netState = net::Client::State::Idle;
  bool netEntered = false;                  // FrontEnd::netOnline done for this session
  const World* netCountersWorld = nullptr;  // the world that got the record's counters
  // the inventory is the server's - asked for once online, replaced by every CargoState of the server, own
  // changes reported (at most every 250 ms)
  bool netCargoReady = false;
  int netPricesCity = 0;    // SEL_CITY of the last price request (0x1E)
  int64_t netPricesAt = 0;  // its time (FUN_004426e0: again after 30000 ms)
  std::array<int, 6> netChatSlots{-1, -1, -1, -1, -1, -1};  // radio memories last sent (0x16; 4 private, 5 trade room)
  inv::Items netCargoLast;
  int netCreditsLast = 0, netClassLast = 0;
  inv::Ship netShipLast;                         // the ship's parts last sent
  uint32_t netHitsApplied = 0, netHitsSent = 0;  // A281: last HitsTaken::seq applied / reported
  int64_t netCargoSentMs = 0;
  std::vector<net::ScoreEvent> netScoreEvents;  // points events for the server (0x90)
  bool netWarsKnown = false;  // the first 0x26 belongs to the start information (DAT_006427f4 = 0)
  // A303: the password of the last login, kept in memory only (a new combat game asks no second time)
  std::string netPassword, netPasswordName;
  bool passwordChangeAsked = false;  // A310: this login also sets a new password
  bool netPasswordFromFile = false;
  std::optional<sarac::net::auth::DeviceKey> deviceKey;  // A313
  bool deviceKeyTried = false;
};

}  // namespace sarac
