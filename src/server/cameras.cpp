#include "server/cameras.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool CameraRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "camera.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "camera rules missing: " + path.string();
    return false;
  }
  CameraRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "MaxCameras") rules.maxCameras = value;
    else if (key == "CameraReach") rules.cameraReach = value;
  }
  if (rules.maxCameras <= 0 || rules.cameraReach <= 0) {
    if (err) *err = "camera rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

std::vector<net::CameraEntry> loadCameras(db::Connection& conn, uint32_t player) {
  std::vector<net::CameraEntry> cameras;
  auto st = conn.prepare(
      "SELECT Name, X, Y, Z, Yaw, Pitch, Rows, Time FROM PlayerCameras WHERE PlayerIndex = ? ORDER BY Seq");
  st->bind(1, int64_t{player});
  while (st->step()) {
    net::CameraEntry camera;
    camera.name = st->text(0);
    camera.x = static_cast<int32_t>(st->integer(1));
    camera.y = static_cast<int32_t>(st->integer(2));
    camera.z = static_cast<int32_t>(st->integer(3));
    camera.yaw = static_cast<int16_t>(st->integer(4));
    camera.pitch = static_cast<int16_t>(st->integer(5));
    std::istringstream rows(st->text(6));
    for (int16_t& row : camera.rows) {
      int x = 0;
      rows >> x;
      row = static_cast<int16_t>(x);
    }
    camera.time = st->integer(7);
    cameras.push_back(std::move(camera));
  }
  return cameras;
}

void saveCameras(db::Connection& conn, uint32_t player, const std::vector<net::CameraEntry>& cameras) {
  db::Transaction transaction(conn);
  auto del = conn.prepare("DELETE FROM PlayerCameras WHERE PlayerIndex = ?");
  del->bind(1, int64_t{player});
  del->step();
  auto ins = conn.prepare(
      "INSERT INTO PlayerCameras (PlayerIndex, Seq, Name, X, Y, Z, Yaw, Pitch, Rows, Time) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (size_t k = 0; k < cameras.size(); ++k) {
    std::string rows;
    for (int16_t row : cameras[k].rows) rows += std::to_string(row) + " ";
    const std::vector<db::Value> vals = {int64_t{player},
                                         int64_t(k),
                                         cameras[k].name,
                                         int64_t{cameras[k].x},
                                         int64_t{cameras[k].y},
                                         int64_t{cameras[k].z},
                                         int64_t{cameras[k].yaw},
                                         int64_t{cameras[k].pitch},
                                         rows,
                                         cameras[k].time};
    for (size_t i = 0; i < vals.size(); ++i) ins->bind(int(i) + 1, vals[i]);
    ins->step();
    ins->reset();
  }
  transaction.commit();
}

}  // namespace sarac::server
