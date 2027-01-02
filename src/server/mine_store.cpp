#include "server/mine_store.h"

namespace sarac::server {

namespace {
constexpr const char* kColumns =
    "Id, OwnerIndex, OwnerCity, PosX, PosY, PosZ, DirX, DirY, DirZ, Kind, HSpeed, VSpeed, Settled, Timer, Damage, Fixed, "
    "Manual, Smart, Stealth, Tag";
}

std::vector<MineField::Entry> loadMines(db::Connection& conn) {
  std::vector<MineField::Entry> out;
  auto st = conn.prepare(std::string("SELECT ") + kColumns + " FROM Mines ORDER BY Id");
  while (st->step()) {
    MineField::Entry entry;
    int column = 0;
    entry.id = static_cast<uint32_t>(st->integer(column++));
    entry.ownerPlayer = static_cast<uint32_t>(st->integer(column++));
    entry.ownerCity = static_cast<int>(st->integer(column++));
    entry.m.pos.x = float(st->real(column++));
    entry.m.pos.y = float(st->real(column++));
    entry.m.pos.z = float(st->real(column++));
    entry.m.dir.x = float(st->real(column++));
    entry.m.dir.y = float(st->real(column++));
    entry.m.dir.z = float(st->real(column++));
    entry.m.kind = static_cast<int>(st->integer(column++));
    entry.m.hspeed = static_cast<int>(st->integer(column++));
    entry.m.vspeed = static_cast<int>(st->integer(column++));
    entry.m.settled = st->integer(column++) != 0;
    entry.m.timer = static_cast<int>(st->integer(column++));
    entry.m.damage = static_cast<int>(st->integer(column++));
    entry.m.fixed = st->integer(column++) != 0;
    entry.m.manual = st->integer(column++) != 0;
    entry.m.smart = st->integer(column++) != 0;
    entry.m.stealth = st->integer(column++) != 0;
    entry.m.tag = static_cast<int>(st->integer(column++));
    if (entry.m.kind < 0 || entry.m.kind > 2) continue;  // foreign rows are skipped
    out.push_back(entry);
  }
  return out;
}

void saveMines(db::Connection& conn, const std::vector<MineField::Entry>& mines) {
  db::Transaction transaction(conn);
  conn.run("DELETE FROM Mines");
  auto st = conn.prepare(std::string("INSERT INTO Mines (") + kColumns +
                         ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (const MineField::Entry& entry : mines) {
    const MineSim& sim = entry.m;
    const std::vector<db::Value> values = {
        int64_t{entry.id},    int64_t{entry.ownerPlayer}, int64_t{entry.ownerCity}, double{sim.pos.x},
        double{sim.pos.y},    double{sim.pos.z},          double{sim.dir.x},        double{sim.dir.y},
        double{sim.dir.z},    int64_t{sim.kind},          int64_t{sim.hspeed},      int64_t{sim.vspeed},
        int64_t{sim.settled}, int64_t{sim.timer},         int64_t{sim.damage},      int64_t{sim.fixed},
        int64_t{sim.manual},  int64_t{sim.smart},         int64_t{sim.stealth},     int64_t{sim.tag}};
    for (size_t i = 0; i < values.size(); ++i) st->bind(int(i) + 1, values[i]);
    st->step();
    st->reset();
  }
  transaction.commit();
}

}  // namespace sarac::server
