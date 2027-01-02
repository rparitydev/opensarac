#include "game/save.h"

#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace sarac {

std::string saveFileName(const std::string& agentName) {
  std::string s;
  for (unsigned char c : agentName) s += std::isalnum(c) ? char(c) : '_';
  if (s.empty()) s = "agent";
  return s + ".sav";
}

bool writeSave(const std::filesystem::path& file, const SaveGame& s) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const auto tmp = file.string() + ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc);
    if (!f) return false;
    f << "OpenSARAC-save 1\n";
    f << "name " << s.name << "\n";
    f << "mode " << s.mode << "\n";
    f << "home " << s.homeCity << "\n";
    f << "credits " << s.player.credits << "\n";
    f << "shipclass " << s.player.shipClass << "\n";
    f << "points " << s.player.points << "\n";
    f << "banned " << s.player.banned << ' ' << s.player.lastHome << "\n";
    for (const auto& c : s.player.carcasses)
      f << "carcass " << c.itemId << ' ' << std::lround(c.x) << ' ' << std::lround(c.y) << ' ' << std::lround(c.z) << ' '
        << std::lround(c.yaw * 1000.0f) / 1000.0 << ' ' << c.bPoints << ' ' << c.bHome << ' ' << c.bBanned << ' '
        << c.variant << ' ' << c.full << ' ' << c.ux << ' ' << c.uy << ' ' << c.uz << ' ' << c.dx << ' ' << c.dy << ' '
        << c.dz << ' ' << c.damage << "\n";  // +0x3CF expulsions, +0x3CE last home; fallen pieces keep variant and frame
    for (const auto& m : s.player.mines)
      f << "mine " << m.kind << ' ' << std::lround(m.x) << ' ' << std::lround(m.y) << ' ' << std::lround(m.z) << ' '
        << std::lround(m.dx * 1000.0f) / 1000.0 << ' ' << std::lround(m.dz * 1000.0f) / 1000.0 << ' ' << m.hspeed << ' '
        << m.vspeed << ' ' << m.timer << ' ' << m.damage << ' ' << m.settled << ' ' << m.fixed << ' ' << m.manual << ' '
        << m.smart << ' ' << m.tag << "\n";
    for (const auto& t : s.player.transports) {
      f << "transport " << t.refinery << ' ' << t.t << ' ' << t.damage << ' ' << t.city << "\n";
      for (const auto& [id, units] : t.goods) f << "transportgoods " << id << ' ' << units << "\n";  // the last transport
    }
    for (const auto& [slot, dmg] : s.deviceDamage) f << "damage " << slot << ' ' << dmg << "\n";
    for (const auto& a : s.armor) f << "armor " << a.slot << ' ' << a.itemId << ' ' << a.damage << ' ' << a.upgrades << "\n";
    f << "tanks " << s.tanks.size() << "\n";
    for (const auto& t : s.tanks) f << "tank " << t.slot << ' ' << t.itemId << ' ' << t.fill << ' ' << t.damage << "\n";
    f << "cargo";
    for (int c : s.player.cargo) f << ' ' << c;
    f << "\ncargoanchor";  // anchor bay per bay (multi-bay goods), -1 = own
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoAnchor.size() ? s.player.cargoAnchor[i] : -1);
    f << "\ncargostate";  // shape state per bay (0 = w x h, 1 = rotated)
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoState.size() ? s.player.cargoState[i] : 0);
    f << "\ncargoammo";  // loaded cartridge id per bay (launchers, -1 = built-in default)
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoAmmo.size() ? s.player.cargoAmmo[i] : -1);
    f << "\ncargodamage";  // damage of cargo devices per bay
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoDamage.size() ? s.player.cargoDamage[i] : 0);
    f << "\ncargoupgrades";  // weapon upgrades per bay (bit i = level i)
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoUpgrades.size() ? s.player.cargoUpgrades[i] : 0);
    f << "\ncargopacked";  // goods containers taken from a refinery (+0xC8)
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoPacked.size() ? s.player.cargoPacked[i] : 0);
    f << "\nweapon " << s.player.activeWeapon;
    for (const auto& r : s.player.refineries) {  // refinery index, ownership, unit level per place
      f << "\nrefinery " << r.index << ' ' << r.state;
      for (int l : r.levels) f << ' ' << l;
      if (r.ownerCity > 0) f << "\nrefowner " << r.ownerCity;
      if (r.autoTransport) f << "\nrefauto 1";
      if (r.account) f << "\nrefaccount " << r.account;
      f << "\nrefdamage";
      for (int d : r.damages) f << ' ' << d;
      f << "\nrefplaced";
      for (long long t : r.placed) f << ' ' << t;
      const RefineryEconomy& e = r.eco;  // contents, leftover points, orders, produced (follow their refinery)
      f << "\nrefpoints " << e.points[0] << ' ' << e.points[1] << ' ' << e.points[2] << ' ' << e.points[3];
      f << "\nrefgoods";
      for (const auto& [id, n] : e.goods) f << ' ' << id << ' ' << n;
      f << "\nrefqueue";
      for (const auto& o : e.queue) f << ' ' << o.itemId << ' ' << o.count;
      f << "\nrefproduced";
      for (const auto& o : e.produced) f << ' ' << o.itemId << ' ' << o.count;
      f << "\nrefqueuemask";  // upgrade masks (+0x14) per entry
      for (const auto& o : e.queue) f << ' ' << o.mask;
      f << "\nrefproducedmask";
      for (const auto& o : e.produced) f << ' ' << o.mask;
    }
    for (const auto& o : s.player.outposts) {  // outpost index, control box city per platform
      f << "\noutpost " << o.index;
      for (int b : o.boxes) f << ' ' << b;
    }
    for (const auto& c : s.player.cameras) {  // camera2: x y z yaw pitch rows (f u s) name (last, may contain spaces)
      f << "\ncamera2 " << c.x << ' ' << c.y << ' ' << c.z << ' ' << c.yaw << ' ' << c.pitch;
      for (int k = 0; k < 3; ++k) f << ' ' << c.f[k];
      for (int k = 0; k < 3; ++k) f << ' ' << c.u[k];
      for (int k = 0; k < 3; ++k) f << ' ' << c.s[k];
      f << ' ' << c.name;
    }
    if (s.player.capsule) f << "\ncapsule 1";
    if (s.player.salaryRest) f << "\nsalary " << s.player.salaryRest;  // +0x3DC (own savegame line)
    if (s.player.dormant)  // position at sea after the dormant mode
      f << "\ndormant " << std::lround(s.player.seaX) << ' ' << std::lround(s.player.seaY) << ' ' << std::lround(s.player.seaZ)
        << ' ' << s.player.seaYaw << ' '
        << (s.player.dormantDeep ? 1 : 0) << ' ' << s.player.dormantSince;
    f << "\ncargofill";  // fill level per bay (-1 = full)
    for (size_t i = 0; i < s.player.cargo.size(); ++i)
      f << ' ' << (i < s.player.cargoFill.size() ? s.player.cargoFill[i] : -1);
    f << "\n";
    if (!f) return false;
  }
  std::filesystem::rename(tmp, file, ec);  // atomic replace: a crash never leaves a half-written save
  return !ec;
}

std::optional<SaveGame> readSave(const std::filesystem::path& file) {
  std::ifstream f(file);
  std::string line;
  if (!f || !std::getline(f, line) || line.rfind("OpenSARAC-save", 0) != 0) return std::nullopt;
  SaveGame s;
  while (std::getline(f, line)) {
    std::istringstream ss(line);
    std::string k;
    ss >> k;
    if (k == "name") std::getline(ss >> std::ws, s.name);
    else if (k == "mode") ss >> s.mode;
    else if (k == "home") ss >> s.homeCity;
    else if (k == "credits") ss >> s.player.credits;
    else if (k == "damage") {
      int slot = 0, dmg = 0;
      if (ss >> slot >> dmg) s.deviceDamage.push_back({slot, dmg});
    } else if (k == "tanks") {
      s.hasTanks = true;
    } else if (k == "tank") {
      SaveGame::TankEntry t;
      if (ss >> t.slot >> t.itemId >> t.fill) {
        if (!(ss >> t.damage)) t.damage = 0;
        s.tanks.push_back(t);
      }
    } else if (k == "armor") {
      SaveGame::ArmorEntry a;
      if (ss >> a.slot >> a.itemId >> a.damage) {
        if (!(ss >> a.upgrades)) a.upgrades = 0;  // older saves without the upgrade mask
        s.armor.push_back(a);
      }
    } else if (k == "shipclass") ss >> s.player.shipClass;
    else if (k == "points") ss >> s.player.points;
    else if (k == "banned") ss >> s.player.banned >> s.player.lastHome;
    else if (k == "carcass") {
      Player::SavedCarcass c;
      if (ss >> c.itemId >> c.x >> c.y >> c.z >> c.yaw >> c.bPoints >> c.bHome >> c.bBanned) {
        ss >> c.variant >> c.full >> c.ux >> c.uy >> c.uz >> c.dx >> c.dy >> c.dz >> c.damage;  // optional (older saves)
        s.player.carcasses.push_back(c);
      }
    }
    else if (k == "mine") {
      Player::SavedMine m;
      if (ss >> m.kind >> m.x >> m.y >> m.z >> m.dx >> m.dz >> m.hspeed >> m.vspeed >> m.timer >> m.damage >> m.settled >>
          m.fixed >> m.manual >> m.smart) {
        if (!(ss >> m.tag)) m.tag = -2;  // optional (older saves)
        s.player.mines.push_back(m);
      }
    }
    else if (k == "transport") {
      Player::SavedTransport t;
      if (ss >> t.refinery >> t.t >> t.damage) {
        std::getline(ss >> std::ws, t.city);
        s.player.transports.push_back(t);
      }
    }
    else if (k == "transportgoods") {
      int id = 0, units = 0;
      if (ss >> id >> units && !s.player.transports.empty()) s.player.transports.back().goods.push_back({id, units});
    }
    else if (k == "cargoanchor") {
      s.player.cargoAnchor.clear();
      for (int c; ss >> c;) s.player.cargoAnchor.push_back(c);
    } else if (k == "cargoammo") {
      s.player.cargoAmmo.clear();
      for (int c; ss >> c;) s.player.cargoAmmo.push_back(c);
    } else if (k == "refinery") {
      Player::RefineryState r;
      if (ss >> r.index >> r.state) {
        for (int l; ss >> l;) r.levels.push_back(l);
        s.player.refineries.push_back(r);
      }
    } else if (k == "refauto" && !s.player.refineries.empty()) {
      int on = 0;
      ss >> on;
      s.player.refineries.back().autoTransport = on != 0;
    } else if (k == "refaccount" && !s.player.refineries.empty()) {
      ss >> s.player.refineries.back().account;
    } else if (k == "refowner" && !s.player.refineries.empty()) {
      ss >> s.player.refineries.back().ownerCity;
    } else if (k == "dormant") {
      int deep = 0;
      if (ss >> s.player.seaX >> s.player.seaY >> s.player.seaZ >> s.player.seaYaw >> deep) {
        s.player.dormant = true;
        s.player.dormantDeep = deep != 0;
        if (!(ss >> s.player.dormantSince)) s.player.dormantSince = 0;  // older saves without time
      }
    } else if (k == "salary") {
      ss >> s.player.salaryRest;
    } else if (k == "capsule") {
      int v = 0;
      ss >> v;
      s.player.capsule = v != 0;
    } else if (k == "camera" || k == "camera2") {
      Player::Camera c;
      if (ss >> c.x >> c.y >> c.z >> c.yaw >> c.pitch) {
        bool rows = k == "camera2";
        if (rows)
          for (int* r : {c.f, c.u, c.s})
            for (int i = 0; i < 3; ++i) rows = rows && bool(ss >> r[i]);
        if (!rows) {  // old line: rows from yaw / pitch (no roll)
          const double cy = std::cos(c.yaw), sy = std::sin(c.yaw), cp = std::cos(c.pitch), sp = std::sin(c.pitch);
          const double fv[3] = {sy * cp, sp, cy * cp}, uv[3] = {-sy * sp, cp, -cy * sp}, sv[3] = {cy, 0, -sy};
          for (int i = 0; i < 3; ++i) {
            c.f[i] = int(std::lround(fv[i] * 1024));
            c.u[i] = int(std::lround(uv[i] * 1024));
            c.s[i] = int(std::lround(sv[i] * 1024));
          }
        }
        std::getline(ss >> std::ws, c.name);
        s.player.cameras.push_back(c);
      }
    } else if (k == "outpost") {
      Player::OutpostState o;
      if (ss >> o.index) {
        for (int b; ss >> b;) o.boxes.push_back(b);
        s.player.outposts.push_back(o);
      }
    } else if (k == "cargodamage") {
      s.player.cargoDamage.clear();
      for (int c; ss >> c;) s.player.cargoDamage.push_back(c);
    } else if (k == "cargoupgrades") {
      s.player.cargoUpgrades.clear();
      for (int c; ss >> c;) s.player.cargoUpgrades.push_back(c);
    } else if (k == "cargopacked") {
      s.player.cargoPacked.clear();
      for (int c; ss >> c;) s.player.cargoPacked.push_back(c);
    } else if (k.rfind("ref", 0) == 0 && k != "refinery" && !s.player.refineries.empty()) {
      RefineryEconomy& e = s.player.refineries.back().eco;
      if (k == "refpoints") ss >> e.points[0] >> e.points[1] >> e.points[2] >> e.points[3];
      if (k == "refdamage")
        for (int d; ss >> d;) s.player.refineries.back().damages.push_back(d);
      if (k == "refplaced")
        for (long long t; ss >> t;) s.player.refineries.back().placed.push_back(t);
      if (k == "refqueuemask" || k == "refproducedmask") {
        auto& list = k == "refqueuemask" ? e.queue : e.produced;
        size_t i = 0;
        for (int m; ss >> m && i < list.size(); ++i) list[i].mask = m;
        continue;
      }
      for (int a, b; k != "refpoints" && k != "refdamage" && k != "refplaced" && ss >> a >> b;) {
        if (k == "refgoods") e.goods.push_back({a, b});
        else if (k == "refqueue") e.queue.push_back({a, b});
        else if (k == "refproduced") e.produced.push_back({a, b});
      }
    } else if (k == "weapon") {
      ss >> s.player.activeWeapon;
    } else if (k == "cargofill") {
      s.player.cargoFill.clear();
      for (int c; ss >> c;) s.player.cargoFill.push_back(c);
    } else if (k == "cargostate") {
      s.player.cargoState.clear();
      for (int c; ss >> c;) s.player.cargoState.push_back(c);
    } else if (k == "cargo") {  // one value per bay (12/24/36 depending on the ship class)
      s.player.cargo.clear();
      for (int c; ss >> c;) s.player.cargo.push_back(c);
    }
  }
  return s;
}

}  // namespace sarac
