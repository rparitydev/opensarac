#include "game/moneylog.h"

#include "core/catalog.h"

#include <cstdio>
#include <cstring>
#include <fstream>

namespace sarac {
namespace {
constexpr size_t kRec = 0x70;

void put(std::vector<uint8_t>& o, const MoneyRecord& r) {
  uint8_t b[kRec] = {};
  b[0] = r.mon; b[1] = r.day; b[2] = r.year; b[3] = r.hour; b[4] = r.minute;
  std::strncpy(reinterpret_cast<char*>(b + 5), r.a.c_str(), 0x21);   // _strncpy(.., 0x21), +0x25 = 0
  b[0x25] = 0;
  std::strncpy(reinterpret_cast<char*>(b + 0x26), r.b.c_str(), 0x40);  // _strncpy(.., 0x40), +0x65 = 0
  b[0x65] = 0;
  b[0x66] = r.kind;
  b[0x67] = r.unit;
  std::memcpy(b + 0x68, &r.qty, 4);
  std::memcpy(b + 0x6C, &r.sum, 4);
  o.insert(o.end(), b, b + kRec);
}

int dayValue(int year, int mon, int day) { return year * 365 + mon * 30 + day; }
}  // namespace

std::vector<MoneyRecord> readMoney(const std::filesystem::path& file) {
  std::vector<MoneyRecord> out;
  std::ifstream f(file, std::ios::binary);
  uint8_t b[kRec];
  while (f.read(reinterpret_cast<char*>(b), kRec)) {
    MoneyRecord r;
    r.mon = b[0]; r.day = b[1]; r.year = b[2]; r.hour = b[3]; r.minute = b[4];
    r.a.assign(reinterpret_cast<const char*>(b + 5), strnlen(reinterpret_cast<const char*>(b + 5), 0x21));
    r.b.assign(reinterpret_cast<const char*>(b + 0x26), strnlen(reinterpret_cast<const char*>(b + 0x26), 0x40));
    r.kind = b[0x66];
    r.unit = b[0x67];
    std::memcpy(&r.qty, b + 0x68, 4);
    std::memcpy(&r.sum, b + 0x6C, 4);
    out.push_back(r);
  }
  return out;
}

bool addMoney(const std::filesystem::path& file, const std::string& a, const std::string& b, int kind, int unit, int qty,
              int sum, std::time_t now) {
  MoneyRecord r;
  std::tm lt{};
#ifdef _WIN32
  localtime_s(&lt, &now);
#else
  localtime_r(&now, &lt);
#endif
  r.mon = uint8_t(lt.tm_mon + 1);
  r.day = uint8_t(lt.tm_mday);
  r.year = uint8_t((lt.tm_year + 1900) % 100);
  r.hour = uint8_t(lt.tm_hour);
  r.minute = uint8_t(lt.tm_min);
  r.a = a;
  r.b = b;
  r.kind = uint8_t(kind);
  r.unit = uint8_t(unit);
  r.qty = qty;
  r.sum = sum;
  std::vector<uint8_t> o;
  const int limit = dayValue(r.year, r.mon, r.day) - 31;
  for (const MoneyRecord& old : readMoney(file))
    if (limit < dayValue(old.year, old.mon, old.day)) put(o, old);
  put(o, r);
  const std::filesystem::path tmp = file.parent_path() / "money.tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;  // "Can't create money records file"
    f.write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size()));
  }
  std::error_code ec;
  std::filesystem::remove(file, ec);
  std::filesystem::rename(tmp, file, ec);
  return !ec;
}

MoneyCells moneyCells(const MoneyRecord& r, const Catalog& cat) {
  MoneyCells c;
  char buf[64];
  if (!(r.kind & 0x80)) {
    std::snprintf(buf, sizeof buf, "%02d.%02d.%02d", r.mon, r.day, r.year);
    c.date = buf;
    std::snprintf(buf, sizeof buf, "%02d:%02d", r.hour, r.minute);
    c.time = buf;
    static const int kKind[11] = {91, 92, 93, 94, 95, 209, 250, 92, 329, 330, 331};  // jump table 0x4ef900
    if ((r.kind & 0x7F) <= 10) c.kind = cat.text(kKind[r.kind & 0x7F]);
  }
  if (r.qty == -1) c.qty = "0";
  else if (r.qty != 0) c.qty = std::to_string(r.qty);
  if (r.unit == 0) c.qty += cat.text(344);  // "kg"
  else if (r.unit == 2) c.qty += " %";
  if (r.sum != 0) c.sum = std::to_string(r.sum);
  c.a = r.a;
  c.b = r.b;
  return c;
}

DeviceMoney deviceMoney(const Catalog& cat, const CatalogItem& it, int fill, int capacity, bool packed) {
  DeviceMoney d;
  d.name = it.name;
  switch (it.refill) {
    case Refill::Goods:  // KLP_GOODS_CONTAINER: +0x110 / +0x114 / +0x118 / +0x120 / +0x124 / +0x128 = FUN_004193f0 ..
      d.name = packed ? cat.text(361) + " " + it.name : it.name;
      d.unit = 0;
      d.qty = fill;
      d.refillQty = capacity - fill;
      break;
    case Refill::Cartridge:
    case Refill::Launcher: {  // FUN_0055a060 ..: the content name of the class
      static const std::pair<const char*, int> kNames[] = {
          {"LIGHT_TORPEDO", 523}, {"SHOCK_TORPEDO", 524}, {"HEAVY_TORPEDO", 525}, {"HARPOON", 526},
          {"COMBAT_MINES", 527},  {"FLOATING_MINES", 528}, {"DEPTH_CHARGER", 529}, {"NET_ARRAY", 530}};
      for (const auto& [kw, txt] : kNames)
        if (it.keyword.rfind(kw, 0) == 0) d.subName = cat.text(txt);
      d.sub = true;
      d.amount = fill;
      d.missing = capacity - fill;
      break;
    }
    case Refill::Oxygen:
    case Refill::Power:
      d.sub = true;
      d.subName = cat.text(it.refill == Refill::Oxygen ? 246 : 247);
      d.amount = fill;
      d.missing = capacity - fill;
      break;
    default:
      if (it.keyword == "BURST_EMITTER") {  // +0x12C FUN_0055ba10 (text 531), +0x124 FUN_0055ba20 (+0xB0 shots)
        d.sub = true;
        d.subName = cat.text(531);
        d.amount = fill;
      }
      break;
  }
  return d;
}

}  // namespace sarac
