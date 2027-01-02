// Self test netCargo: parts of its online session in their own files. They run in order on the one server of the
// section with its two clients ada and bob (stations adaStation, bobStation), and use the state the earlier parts left.
#pragma once
#include <functional>

#include "selftest/common.h"

struct CargoSession {
  NetRig& rig;
  sarac::server::Config& cfg;
  sarac::server::GameData& gd;
  sarac::net::Client &ada, &bob;
  uint16_t adaStation, bobStation;
  sarac::server::Server::Session& bobSession;  // Bob's session on the server
  sarac::net::SubState& bobState;  // Bob's last reported state
  std::function<sarac::server::Server::Session&(uint16_t)> sess;  // the session of a station (a blank one when gone)
};

// A251: refineries - every refinery at the login, control units only with the server's rules, its inventory and the
// beam's reach, hits only after a shot and within the limits; a lost level 1 frees it (also the points of A252)
void cargoRefineries(CargoSession& cargo, bool& refineryNet, bool& refineryScoreNet);
