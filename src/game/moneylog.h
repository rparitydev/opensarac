// Money records (the "Kontoauszug"): FUN_004c3430 writes money.dat, FUN_004ef3c0 shows it. docs/gameplay/11_economy_points.md
#pragma once
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace sarac {
struct Catalog;
struct CatalogItem;

// One 0x70-byte record of money.dat: +0 month, day, year % 100, hour, minute; +5 text a (32 + NUL); +0x26 text b
// (63 + NUL); +0x66 kind (0 Kaufen, 1/7 Verkaufen, 2 Reparieren, 3 Senden, 4 Empfangen, 5 Sold, 6 Bonus, 8 Aufladen,
// 9 Ausbau von, 10 Komplettreparatur; | 0x80 = continuation line without date / time); +0x67 unit (0 "kg", 2 " %",
// else none); +0x68 amount; +0x6C sum
struct MoneyRecord {
  uint8_t mon = 0, day = 0, year = 0, hour = 0, minute = 0;
  std::string a, b;
  uint8_t kind = 0, unit = 0;
  int32_t qty = 0, sum = 0;
};

std::vector<MoneyRecord> readMoney(const std::filesystem::path& file);
// FUN_004c3430: date and time of `now` (local time, GetLocalTime in the single player), keeps the old records newer
// than 31 days (year * 365 + month * 30 + day) and appends the new one (via money.tmp)
bool addMoney(const std::filesystem::path& file, const std::string& a, const std::string& b, int kind, int unit, int qty,
              int sum, std::time_t now);

// FUN_004ef3c0: the seven cells of a record (date "%02d.%02d.%02d" = month.day.year, time "%02d:%02d", a, kind text,
// b, amount + unit, sum); continuation lines (kind & 0x80) have empty date / time / kind
struct MoneyCells { std::string date, time, a, kind, b, qty, sum; };
MoneyCells moneyCells(const MoneyRecord& r, const Catalog& cat);

// What a device contributes to its records (vtables of the device classes): name +0xC, unit (+0x30 != 0 -> 1, goods
// 0), a continuation line (+0x11C) with its text (+0x12C -> +0x1EC: cartridge / launcher content name 523..530,
// tanks 246 / 247, burst emitter 531 "Schuß") and amount (+0x120 / +0x124: fill / loaded shots / shots), the refill
// amount (+0x128 = capacity - fill) and the amounts of the main line (+0x110 / +0x114 sale / purchase: goods fill,
// else 1; +0x118 refill: goods capacity - fill, else 0)
struct DeviceMoney {
  std::string name;
  int unit = 1;
  bool sub = false;
  std::string subName;
  int qty = 1, refillQty = 0, amount = 0, missing = 0;
};
DeviceMoney deviceMoney(const Catalog& cat, const CatalogItem& it, int fill, int capacity, bool packed);

}  // namespace sarac
