#include "server/cameras.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool CameraRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "camera.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "camera rules missing: " + p.string();
    return false;
  }
  CameraRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "MaxCameras") r.maxCameras = v;
    else if (key == "CameraReach") r.cameraReach = v;
  }
  if (r.maxCameras <= 0 || r.cameraReach <= 0) {
    if (err) *err = "camera rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

std::vector<net::CameraEntry> loadCameras(db::Connection& c, uint32_t player) {
  std::vector<net::CameraEntry> v;
  auto st = c.prepare("SELECT Name, X, Y, Z, Yaw, Pitch, Rows, Time FROM PlayerCameras WHERE PlayerIndex = ? ORDER BY Seq");
  st->bind(1, int64_t{player});
  while (st->step()) {
    net::CameraEntry e;
    e.name = st->text(0);
    e.x = static_cast<int32_t>(st->integer(1));
    e.y = static_cast<int32_t>(st->integer(2));
    e.z = static_cast<int32_t>(st->integer(3));
    e.yaw = static_cast<int16_t>(st->integer(4));
    e.pitch = static_cast<int16_t>(st->integer(5));
    std::istringstream rows(st->text(6));
    for (int16_t& r : e.rows) {
      int x = 0;
      rows >> x;
      r = static_cast<int16_t>(x);
    }
    e.time = st->integer(7);
    v.push_back(std::move(e));
  }
  return v;
}

void saveCameras(db::Connection& c, uint32_t player, const std::vector<net::CameraEntry>& v) {
  db::Transaction t(c);
  auto del = c.prepare("DELETE FROM PlayerCameras WHERE PlayerIndex = ?");
  del->bind(1, int64_t{player});
  del->step();
  auto ins = c.prepare("INSERT INTO PlayerCameras (PlayerIndex, Seq, Name, X, Y, Z, Yaw, Pitch, Rows, Time) "
                       "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (size_t k = 0; k < v.size(); ++k) {
    std::string rows;
    for (int16_t r : v[k].rows) rows += std::to_string(r) + " ";
    const std::vector<db::Value> vals = {int64_t{player}, int64_t(k), v[k].name, int64_t{v[k].x}, int64_t{v[k].y},
                                         int64_t{v[k].z}, int64_t{v[k].yaw}, int64_t{v[k].pitch}, rows, v[k].time};
    for (size_t i = 0; i < vals.size(); ++i) ins->bind(int(i) + 1, vals[i]);
    ins->step();
    ins->reset();
  }
  t.commit();
}

}  // namespace sarac::server
