// Remote cameras of the players on the server: set (0x9C), delete (0x9D) and the list at the login
// (0x9E), table PlayerCameras (schema v9). Rules from
// config/server/camera.cfg (own, A257). docs/server.md
#pragma once
#include <string>
#include <vector>

#include "net/protocol.h"
#include "server/db/database.h"

namespace sarac::server {

struct CameraRules {
  int maxCameras = 0;   // per player
  int cameraReach = 0;  // cm, |dx| + |dz| between the camera and the SARAC
  bool load(const std::string& dir, std::string* err = nullptr);
};

std::vector<net::CameraEntry> loadCameras(db::Connection& conn, uint32_t player);
void saveCameras(db::Connection& conn, uint32_t player, const std::vector<net::CameraEntry>& cameras);

}  // namespace sarac::server
