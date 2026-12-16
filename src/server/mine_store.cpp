#include "server/mine_store.h"

namespace sarac::server {

namespace {
constexpr const char* kColumns =
    "Id, OwnerIndex, OwnerCity, PosX, PosY, PosZ, DirX, DirY, DirZ, Kind, HSpeed, VSpeed, Settled, Timer, Damage, Fixed, "
    "Manual, Smart, Stealth, Tag";
}

std::vector<MineField::Entry> loadMines(db::Connection& c) {
  std::vector<MineField::Entry> out;
  auto st = c.prepare(std::string("SELECT ") + kColumns + " FROM Mines ORDER BY Id");
  while (st->step()) {
    MineField::Entry e;
    int k = 0;
    e.id = static_cast<uint32_t>(st->integer(k++));
    e.ownerPlayer = static_cast<uint32_t>(st->integer(k++));
    e.ownerCity = static_cast<int>(st->integer(k++));
    e.m.pos.x = float(st->real(k++));
    e.m.pos.y = float(st->real(k++));
    e.m.pos.z = float(st->real(k++));
    e.m.dir.x = float(st->real(k++));
    e.m.dir.y = float(st->real(k++));
    e.m.dir.z = float(st->real(k++));
    e.m.kind = static_cast<int>(st->integer(k++));
    e.m.hspeed = static_cast<int>(st->integer(k++));
    e.m.vspeed = static_cast<int>(st->integer(k++));
    e.m.settled = st->integer(k++) != 0;
    e.m.timer = static_cast<int>(st->integer(k++));
    e.m.damage = static_cast<int>(st->integer(k++));
    e.m.fixed = st->integer(k++) != 0;
    e.m.manual = st->integer(k++) != 0;
    e.m.smart = st->integer(k++) != 0;
    e.m.stealth = st->integer(k++) != 0;
    e.m.tag = static_cast<int>(st->integer(k++));
    if (e.m.kind < 0 || e.m.kind > 2) continue;  // foreign rows are skipped
    out.push_back(e);
  }
  return out;
}

void saveMines(db::Connection& c, const std::vector<MineField::Entry>& mines) {
  db::Transaction t(c);
  c.run("DELETE FROM Mines");
  auto st = c.prepare(std::string("INSERT INTO Mines (") + kColumns +
                      ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (const MineField::Entry& e : mines) {
    const MineSim& m = e.m;
    const std::vector<db::Value> v = {
        int64_t{e.id}, int64_t{e.ownerPlayer}, int64_t{e.ownerCity}, double{m.pos.x}, double{m.pos.y},
        double{m.pos.z}, double{m.dir.x}, double{m.dir.y}, double{m.dir.z}, int64_t{m.kind}, int64_t{m.hspeed},
        int64_t{m.vspeed}, int64_t{m.settled}, int64_t{m.timer}, int64_t{m.damage}, int64_t{m.fixed},
        int64_t{m.manual}, int64_t{m.smart}, int64_t{m.stealth}, int64_t{m.tag}};
    for (size_t i = 0; i < v.size(); ++i) st->bind(int(i) + 1, v[i]);
    st->step();
    st->reset();
  }
  t.commit();
}

}  // namespace sarac::server
