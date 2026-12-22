#include "net/protocol.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace sarac::net {

std::vector<uint8_t> encode(const Hello& m) {
  return Writer(MsgType::Hello).u32(m.magic).u16(m.version).str(m.name).u8(m.gameMode).u8(m.arena).data();
}
std::vector<uint8_t> encode(const Welcome& m) {
  return Writer(MsgType::Welcome).u16(m.station).i64(m.serverTime).u8(m.newPlayer ? 1 : 0).u16(m.kills).u16(m.downed).u16(m.crashes)
      .raw(m.serverProof).u8(m.passwordChanged ? 1 : 0).data();
}
std::vector<uint8_t> encode(const Reject& m) {
  return Writer(MsgType::Reject).u8(static_cast<uint8_t>(m.reason)).str(m.text).data();
}
std::vector<uint8_t> encode(const AuthChallenge& m) {
  return Writer(MsgType::AuthChallenge).u8(m.newAccount ? 1 : 0).raw(m.salt).u32(m.iterations).raw(m.serverNonce)
      .u32(m.newIterations).u8(m.keyLogin ? 1 : 0).raw(m.serverEph).data();
}
std::vector<uint8_t> encode(const AuthReply& m) {
  return Writer(MsgType::AuthReply).u8(m.keyLogin ? 2 : m.newAccount ? 1 : 0).raw(m.clientNonce).raw(m.proof).raw(m.serverKey)
      .u8(m.change ? 1 : 0).raw(m.newSalt).raw(m.newStoredKey).raw(m.newServerKey).raw(m.clientEph).raw(m.device)
      .raw(m.signature).data();
}
std::vector<uint8_t> encode(const TimeRequest& m) { return Writer(MsgType::TimeRequest).i64(m.clientTime).data(); }
std::vector<uint8_t> encode(const TimeReply& m) {
  return Writer(MsgType::TimeReply).i64(m.clientTime).i64(m.serverTime).data();
}
std::vector<uint8_t> encodeBye() { return Writer(MsgType::Bye).data(); }

std::optional<MsgType> peekType(const std::vector<uint8_t>& d) {
  if (d.size() < 2) return std::nullopt;
  return Reader(d).type();
}

std::optional<Hello> decodeHello(const std::vector<uint8_t>& d) {
  Reader r(d);
  Hello m;
  m.magic = r.u32();
  m.version = r.u16();
  m.name = r.str(kMaxNameLen);
  m.gameMode = r.u8();
  m.arena = r.u8();
  if (r.type() != MsgType::Hello || !r.complete()) return std::nullopt;
  return m;
}

std::optional<Welcome> decodeWelcome(const std::vector<uint8_t>& d) {
  Reader r(d);
  Welcome m;
  m.station = r.u16();
  m.serverTime = r.i64();
  m.newPlayer = r.u8() != 0;
  m.kills = r.u16();
  m.downed = r.u16();
  m.crashes = r.u16();
  r.raw(m.serverProof);
  const uint8_t changed = r.u8();
  m.passwordChanged = changed == 1;
  if (r.type() != MsgType::Welcome || !r.complete() || changed > 1) return std::nullopt;
  return m;
}

std::string versionRejectText(int protocol, const std::string& program, const std::string& downloadUrl) {
  std::string t = "protocol version " + std::to_string(protocol) + " (OpenSARAC " + program + ")";
  if (!downloadUrl.empty()) t += "; download: " + downloadUrl;
  return t;
}

std::optional<VersionReject> parseVersionReject(const std::string& text) {
  static const std::string kProto = "protocol version ", kProgram = "(OpenSARAC ", kDownload = "; download: ";
  const size_t p = text.find(kProto);
  if (p == std::string::npos) return std::nullopt;
  VersionReject v;
  size_t i = p + kProto.size();
  if (i >= text.size() || text[i] < '0' || text[i] > '9') return std::nullopt;
  while (i < text.size() && text[i] >= '0' && text[i] <= '9' && v.protocol < 100000) v.protocol = v.protocol * 10 + (text[i++] - '0');
  if (const size_t a = text.find(kProgram, i); a != std::string::npos) {
    const size_t b = text.find(')', a);
    if (b != std::string::npos) v.program = text.substr(a + kProgram.size(), std::min<size_t>(b - a - kProgram.size(), 32));
  }
  for (char c : v.program)  // a version number only: digits, dots, letters, '-' / '+'
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '+') return std::nullopt;
  if (const size_t d = text.find(kDownload, i); d != std::string::npos) {
    std::string u = text.substr(d + kDownload.size());
    // shown to the player as it is: only a plain https address of reasonable length, printable ASCII without spaces
    bool plain = u.rfind("https://", 0) == 0 && u.size() <= 120;
    for (char c : u) plain = plain && c > ' ' && c < 0x7F;
    if (plain) v.download = u;
  }
  return v;
}

std::optional<Reject> decodeReject(const std::vector<uint8_t>& d) {
  Reader r(d);
  Reject m;
  m.reason = static_cast<RejectReason>(r.u8());
  m.text = r.str(256);
  if (r.type() != MsgType::Reject || !r.complete()) return std::nullopt;
  return m;
}

std::optional<AuthChallenge> decodeAuthChallenge(const std::vector<uint8_t>& d) {
  Reader r(d);
  AuthChallenge m;
  const uint8_t kind = r.u8();
  m.newAccount = kind == 1;
  r.raw(m.salt);
  m.iterations = r.u32();
  r.raw(m.serverNonce);
  m.newIterations = r.u32();
  const uint8_t keys = r.u8();
  m.keyLogin = keys == 1;
  r.raw(m.serverEph);
  if (r.type() != MsgType::AuthChallenge || !r.complete() || kind > 1 || keys > 1) return std::nullopt;
  return m;
}

std::optional<AuthReply> decodeAuthReply(const std::vector<uint8_t>& d) {
  Reader r(d);
  AuthReply m;
  const uint8_t kind = r.u8();
  m.newAccount = kind == 1;
  m.keyLogin = kind == 2;
  r.raw(m.clientNonce);
  r.raw(m.proof);
  r.raw(m.serverKey);
  const uint8_t change = r.u8();
  m.change = change == 1;
  r.raw(m.newSalt);
  r.raw(m.newStoredKey);
  r.raw(m.newServerKey);
  r.raw(m.clientEph);
  r.raw(m.device);
  r.raw(m.signature);
  if (r.type() != MsgType::AuthReply || !r.complete() || kind > 2 || change > 1 || (m.keyLogin && m.change))
    return std::nullopt;
  return m;
}

std::optional<TimeRequest> decodeTimeRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  TimeRequest m{r.i64()};
  if (r.type() != MsgType::TimeRequest || !r.complete()) return std::nullopt;
  return m;
}

std::optional<TimeReply> decodeTimeReply(const std::vector<uint8_t>& d) {
  Reader r(d);
  TimeReply m;
  m.clientTime = r.i64();
  m.serverTime = r.i64();
  if (r.type() != MsgType::TimeReply || !r.complete()) return std::nullopt;
  return m;
}

namespace {
void put(Writer& w, const SubState& s) {
  w.i64(s.netTime).i32(s.pos[0]).i32(s.pos[1]).i32(s.pos[2]);
  w.u16(static_cast<uint16_t>(s.yaw)).u16(static_cast<uint16_t>(s.pitch)).u16(static_cast<uint16_t>(s.roll));
  for (int16_t v : s.vel) w.u16(static_cast<uint16_t>(v));
  w.u8(s.shipType).u32(s.flags).u16(s.towedBy).u8(s.noise).u8(s.remain);
  w.u8(static_cast<uint8_t>(s.throttlePct)).u8(s.light);
  const size_t n = std::min(s.weapons.size(), kMaxWeaponEntries);
  w.u8(static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) {
    const WeaponEntry& e = s.weapons[i];
    w.u8(e.type).u8(e.id).i32(e.pos[0]).i32(e.pos[1]).i32(e.pos[2]);
    w.u16(static_cast<uint16_t>(e.yaw)).u16(static_cast<uint16_t>(e.pitch)).u16(e.speed).u16(e.maxSpeed);
    w.u16(static_cast<uint16_t>(e.roll));
  }
  w.u8(s.kingpin ? 1 : 0);
  if (const auto& k = s.kingpin) {
    w.u8(k->id).u16(k->target).u16(static_cast<uint16_t>(k->speed)).u16(k->dist);
    for (int16_t v : k->fwd) w.u16(static_cast<uint16_t>(v));
    for (int16_t v : k->side) w.u16(static_cast<uint16_t>(v));
  }
  const size_t ne = std::min(s.escorts.size(), kMaxEscorts);
  w.u8(static_cast<uint8_t>(ne));
  for (size_t i = 0; i < ne; ++i) {
    const PoliceEscort& e = s.escorts[i];
    w.u8(e.city).u8(e.boat).i32(e.pos[0]).i32(e.pos[1]).i32(e.pos[2]);
    for (int16_t v : e.dir) w.u16(static_cast<uint16_t>(v));
    w.i64(e.time);
  }
}
SubState get(Reader& r) {
  SubState s;
  s.netTime = r.i64();
  for (auto& p : s.pos) p = r.i32();
  s.yaw = static_cast<int16_t>(r.u16());
  s.pitch = static_cast<int16_t>(r.u16());
  s.roll = static_cast<int16_t>(r.u16());
  for (auto& v : s.vel) v = static_cast<int16_t>(r.u16());
  s.shipType = r.u8();
  s.flags = r.u32();
  s.towedBy = r.u16();
  s.noise = r.u8();
  s.remain = r.u8();
  s.throttlePct = static_cast<int8_t>(r.u8());
  s.light = r.u8();
  const size_t n = r.u8();
  if (n > kMaxWeaponEntries) {  // too many: validState refuses the message
    s.weapons.assign(kMaxWeaponEntries + 1, {});
    return s;
  }
  for (size_t i = 0; i < n && !r.fail(); ++i) {
    WeaponEntry e;
    e.type = r.u8();
    e.id = r.u8();
    for (auto& p : e.pos) p = r.i32();
    e.yaw = static_cast<int16_t>(r.u16());
    e.pitch = static_cast<int16_t>(r.u16());
    e.speed = r.u16();
    e.maxSpeed = r.u16();
    e.roll = static_cast<int16_t>(r.u16());
    s.weapons.push_back(e);
  }
  const uint8_t hasKingpin = r.u8();
  if (hasKingpin > 1) {  // validState refuses it
    s.kingpin = KingpinEntry{};
    return s;
  }
  if (hasKingpin) {
    KingpinEntry k;
    k.id = r.u8();
    k.target = r.u16();
    k.speed = static_cast<int16_t>(r.u16());
    k.dist = r.u16();
    for (auto& v : k.fwd) v = static_cast<int16_t>(r.u16());
    for (auto& v : k.side) v = static_cast<int16_t>(r.u16());
    s.kingpin = k;
  }
  const size_t ne = r.u8();
  if (ne > kMaxEscorts) {  // validState refuses it
    s.escorts.assign(kMaxEscorts + 1, {});
    return s;
  }
  for (size_t i = 0; i < ne && !r.fail(); ++i) {
    PoliceEscort e;
    e.city = r.u8();
    e.boat = r.u8();
    for (auto& p : e.pos) p = r.i32();
    for (auto& v : e.dir) v = static_cast<int16_t>(r.u16());
    e.time = r.i64();
    s.escorts.push_back(e);
  }
  return s;
}
bool validState(const SubState& s) {
  if (s.weapons.size() > kMaxWeaponEntries || (s.flags & ~SubState::kKnownFlags) || s.remain > 100) return false;
  if (s.throttlePct < -10 || s.throttlePct > 100 || s.light > 4) return false;
  for (const WeaponEntry& e : s.weapons)
    if (!validWeaponType(e.type) || e.id < 1 || e.id > 63) return false;
  if (s.kingpin && (s.kingpin->id < 1 || s.kingpin->id > 63 || s.kingpin->speed < -1000 || s.kingpin->speed > 1000))
    return false;
  if (s.escorts.size() > kMaxEscorts) return false;
  for (const PoliceEscort& e : s.escorts)
    if (e.city < 1 || e.city > 4 || e.boat > 7) return false;
  return true;
}
std::optional<SubState> decodeState(const std::vector<uint8_t>& d, MsgType t) {
  Reader r(d);
  SubState s = get(r);
  if (r.type() != t || !r.complete() || !validState(s)) return std::nullopt;
  return s;
}
}  // namespace

int16_t packAngle(float rad) {
  constexpr double kPi = 3.14159265358979323846;
  double a = std::fmod(static_cast<double>(rad), 2 * kPi);
  if (a >= kPi) a -= 2 * kPi;
  if (a < -kPi) a += 2 * kPi;
  return static_cast<int16_t>(std::clamp(std::lround(a * 32768.0 / kPi), -32768L, 32767L));
}
float unpackAngle(int16_t a) { return static_cast<float>(a * 3.14159265358979323846 / 32768.0); }

std::vector<uint8_t> encode(const SubState& m) {
  Writer w(MsgType::SubState);
  put(w, m);
  return w.data();
}
std::vector<uint8_t> encodeCorrection(const SubState& m) {
  Writer w(MsgType::Correction);
  put(w, m);
  return w.data();
}
std::vector<uint8_t> encode(const Sightings& m) {
  Writer w(MsgType::Sightings);
  w.u8(static_cast<uint8_t>(std::min(m.subs.size(), kMaxSightings)));
  for (size_t i = 0; i < m.subs.size() && i < kMaxSightings; ++i) {
    w.u16(m.subs[i].station);
    put(w, m.subs[i].state);
  }
  return w.data();
}
std::optional<SubState> decodeSubState(const std::vector<uint8_t>& d) { return decodeState(d, MsgType::SubState); }
std::optional<SubState> decodeCorrection(const std::vector<uint8_t>& d) { return decodeState(d, MsgType::Correction); }
std::optional<Sightings> decodeSightings(const std::vector<uint8_t>& d) {
  Reader r(d);
  Sightings m;
  const size_t n = r.u8();
  if (n > kMaxSightings) return std::nullopt;
  for (size_t i = 0; i < n && !r.fail(); ++i) {
    Sighting s;
    s.station = r.u16();
    s.state = get(r);
    if (!validState(s.state)) return std::nullopt;
    m.subs.push_back(s);
  }
  if (r.type() != MsgType::Sightings || !r.complete()) return std::nullopt;
  return m;
}

bool validWeaponType(uint8_t t) { return t == 1 || t == 2 || t == 3 || t == 0x13 || t == 0x0E || t == 0x0F; }

std::vector<uint8_t> encode(const WeaponEnded& m) {
  return Writer(MsgType::WeaponEnded).u16(m.station).u8(m.type).u8(m.id).i32(m.pos[0]).i32(m.pos[1]).i32(m.pos[2]).data();
}
std::optional<WeaponEnded> decodeWeaponEnded(const std::vector<uint8_t>& d) {
  Reader r(d);
  WeaponEnded m;
  m.station = r.u16();
  m.type = r.u8();
  m.id = r.u8();
  for (auto& p : m.pos) p = r.i32();
  if (r.type() != MsgType::WeaponEnded || !r.complete() || !validWeaponType(m.type) || m.id < 1 || m.id > 63)
    return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const MineLay& m) {
  return Writer(MsgType::MineLay).u8(m.kind).i32(m.pos[0]).i32(m.pos[1]).i32(m.pos[2]).u16(static_cast<uint16_t>(m.yaw))
      .u16(m.hspeed).u8(m.damage).u8(m.flags).data();
}
std::optional<MineLay> decodeMineLay(const std::vector<uint8_t>& d) {
  Reader r(d);
  MineLay m;
  m.kind = r.u8();
  for (auto& p : m.pos) p = r.i32();
  m.yaw = static_cast<int16_t>(r.u16());
  m.hspeed = r.u16();
  m.damage = r.u8();
  m.flags = r.u8();
  if (r.type() != MsgType::MineLay || !r.complete() || m.kind > 2 || (m.flags & ~7u)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encodeMineIgnite() { return Writer(MsgType::MineIgnite).data(); }

std::vector<uint8_t> encode(const DockRequest& m) {
  Writer w(MsgType::DockRequest);
  w.u16(m.station).i32(m.pos[0]).i32(m.pos[1]).i32(m.pos[2]);
  for (int16_t v : m.fwd) w.u16(static_cast<uint16_t>(v));
  for (int16_t v : m.up) w.u16(static_cast<uint16_t>(v));
  return w.data();
}
std::optional<DockRequest> decodeDockRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  DockRequest m;
  m.station = r.u16();
  for (auto& p : m.pos) p = r.i32();
  for (auto& v : m.fwd) v = static_cast<int16_t>(r.u16());
  for (auto& v : m.up) v = static_cast<int16_t>(r.u16());
  if (r.type() != MsgType::DockRequest || !r.complete()) return std::nullopt;
  for (int k = 0; k < 3; ++k)
    if (m.fwd[k] < -1024 || m.fwd[k] > 1024 || m.up[k] < -1024 || m.up[k] > 1024) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const DockAccept& m) { return Writer(MsgType::DockAccept).u16(m.station).data(); }
std::vector<uint8_t> encode(const DockRelease& m) { return Writer(MsgType::DockRelease).u16(m.station).data(); }
std::optional<DockAccept> decodeDockAccept(const std::vector<uint8_t>& d) {
  Reader r(d);
  DockAccept m{r.u16()};
  if (r.type() != MsgType::DockAccept || !r.complete()) return std::nullopt;
  return m;
}
std::optional<DockRelease> decodeDockRelease(const std::vector<uint8_t>& d) {
  Reader r(d);
  DockRelease m{r.u16()};
  if (r.type() != MsgType::DockRelease || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TowRequest& m) { return Writer(MsgType::TowRequest).u16(m.station).data(); }
std::vector<uint8_t> encode(const TowAnswer& m) {
  return Writer(MsgType::TowAnswer).u16(m.station).u8(m.accept ? 1 : 0).data();
}
std::vector<uint8_t> encode(const TowRelease& m) { return Writer(MsgType::TowRelease).u16(m.station).data(); }
std::optional<TowRequest> decodeTowRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  TowRequest m{r.u16()};
  if (r.type() != MsgType::TowRequest || !r.complete() || m.station == 0) return std::nullopt;
  return m;
}
std::optional<TowAnswer> decodeTowAnswer(const std::vector<uint8_t>& d) {
  Reader r(d);
  TowAnswer m;
  m.station = r.u16();
  const uint8_t a = r.u8();
  if (r.type() != MsgType::TowAnswer || !r.complete() || m.station == 0 || a > 1) return std::nullopt;
  m.accept = a == 1;
  return m;
}
std::vector<uint8_t> encode(const CityEntered& m) {
  return Writer(MsgType::CityEntered).u16(m.station).u8(m.city).data();
}
std::optional<CityEntered> decodeCityEntered(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityEntered m;
  m.station = r.u16();
  m.city = r.u8();
  if (r.type() != MsgType::CityEntered || !r.complete() || m.city < 1 || m.city > 6) return std::nullopt;
  return m;
}
std::optional<TowRelease> decodeTowRelease(const std::vector<uint8_t>& d) {
  Reader r(d);
  TowRelease m{r.u16()};
  if (r.type() != MsgType::TowRelease || !r.complete() || m.station == 0) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CargoState& m) {
  Writer w(MsgType::CargoState);
  const size_t n = std::min(m.items.size(), kMaxCargoItems);
  w.i32(m.credits).u8(m.shipClass).u8(static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) {
    const CargoItem& e = m.items[i];
    w.u8(e.bay).u8(e.state).u16(static_cast<uint16_t>(e.id)).u16(static_cast<uint16_t>(e.ammo)).i32(e.fill).i32(e.damage)
        .i32(e.packed).u16(e.upgrades);
  }
  const size_t k = std::min(m.ship.size(), kMaxShipParts);
  w.u8(m.hasShip ? 1 : 0).u8(static_cast<uint8_t>(k));
  for (size_t i = 0; i < k; ++i) {
    const ShipPartEntry& e = m.ship[i];
    w.u8(e.kind).u8(e.slot).u16(static_cast<uint16_t>(e.id)).i32(e.damage).i32(e.fill).u8(e.upgrades);
  }
  w.u32(m.hitsApplied);
  return w.data();
}
std::optional<CargoState> decodeCargoState(const std::vector<uint8_t>& d) {
  Reader r(d);
  CargoState m;
  m.credits = r.i32();
  m.shipClass = r.u8();
  const size_t n = r.u8();
  if (n > kMaxCargoItems) return std::nullopt;
  for (size_t i = 0; i < n && !r.fail(); ++i) {
    CargoItem e;
    e.bay = r.u8();
    e.state = r.u8();
    e.id = static_cast<int16_t>(r.u16());
    e.ammo = static_cast<int16_t>(r.u16());
    e.fill = r.i32();
    e.damage = r.i32();
    e.packed = r.i32();
    e.upgrades = r.u16();
    if (e.state > 2 || e.id < 0) return std::nullopt;
    m.items.push_back(e);
  }
  m.hasShip = r.u8() != 0;
  const size_t k = r.u8();
  if (k > kMaxShipParts) return std::nullopt;
  for (size_t i = 0; i < k && !r.fail(); ++i) {
    ShipPartEntry e;
    e.kind = r.u8();
    e.slot = r.u8();
    e.id = static_cast<int16_t>(r.u16());
    e.damage = r.i32();
    e.fill = r.i32();
    e.upgrades = r.u8();
    if (e.kind > 2) return std::nullopt;
    m.ship.push_back(e);
  }
  m.hitsApplied = r.u32();
  if (r.type() != MsgType::CargoState || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Trade& m) {
  const CargoItem& e = m.item;
  return Writer(MsgType::Trade).u16(m.station).u8(m.kind).u8(m.answer).i32(m.amount).u8(e.bay).u8(e.state)
      .u16(static_cast<uint16_t>(e.id)).u16(static_cast<uint16_t>(e.ammo)).i32(e.fill).i32(e.damage).i32(e.packed)
      .u16(e.upgrades).data();
}
std::optional<Trade> decodeTrade(const std::vector<uint8_t>& d) {
  Reader r(d);
  Trade m;
  m.station = r.u16();
  m.kind = r.u8();
  m.answer = r.u8();
  m.amount = r.i32();
  CargoItem& e = m.item;
  e.bay = r.u8();
  e.state = r.u8();
  e.id = static_cast<int16_t>(r.u16());
  e.ammo = static_cast<int16_t>(r.u16());
  e.fill = r.i32();
  e.damage = r.i32();
  e.packed = r.i32();
  e.upgrades = r.u16();
  if (r.type() != MsgType::Trade || !r.complete() || m.kind > 5 || e.state > 2) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CityPricesRequest& m) { return Writer(MsgType::CityPricesRequest).u8(m.city).data(); }
std::optional<CityPricesRequest> decodeCityPricesRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityPricesRequest m;
  m.city = r.u8();
  if (r.type() != MsgType::CityPricesRequest || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CityPrices& m) {
  Writer w(MsgType::CityPrices);
  w.u8(m.city);
  for (int k = 0; k < 4; ++k) w.i32(m.buy[size_t(k)]).i32(m.sell[size_t(k)]);
  return w.data();
}
std::optional<CityPrices> decodeCityPrices(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityPrices m;
  m.city = r.u8();
  for (int k = 0; k < 4; ++k) {
    m.buy[size_t(k)] = r.i32();
    m.sell[size_t(k)] = r.i32();
  }
  if (r.type() != MsgType::CityPrices || !r.complete() || m.city < 1 || m.city > 6) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CityTrade& m) {
  Writer w(MsgType::CityTrade);
  w.u8(m.kind).u8(m.city).u8(m.outpost);
  for (int32_t v : m.parts) w.i32(v);
  w.u16(uint16_t(m.item)).u16(uint16_t(m.slot)).u16(uint16_t(m.ammo)).i32(m.fill).i32(m.amount).i32(m.price);
  return w.data();
}
std::optional<CityTrade> decodeCityTrade(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityTrade m;
  m.kind = r.u8();
  m.city = r.u8();
  m.outpost = r.u8();
  for (int32_t& v : m.parts) v = r.i32();
  m.item = int16_t(r.u16());
  m.slot = int16_t(r.u16());
  m.ammo = int16_t(r.u16());
  m.fill = r.i32();
  m.amount = r.i32();
  m.price = r.i32();
  if (r.type() != MsgType::CityTrade || !r.complete() || m.kind > 2 || m.city < 1 || m.city > 6 || m.outpost > 12)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryBox& m) {
  return Writer(MsgType::RefineryBox).u8(m.refinery).u8(m.place).u8(m.level).u8(m.stage).u8(m.refused).data();
}
std::optional<RefineryBox> decodeRefineryBox(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryBox m;
  m.refinery = r.u8();
  m.place = r.u8();
  m.level = r.u8();
  m.stage = r.u8();
  const uint8_t refused = r.u8();
  m.refused = refused != 0;
  // the original server: GetLevel <= 5 (OpenSARAC: 1..5)
  if (r.type() != MsgType::RefineryBox || !r.complete() || m.level < 1 || m.level > 5 || m.stage > 1 || refused > 1)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryDamage& m) {
  return Writer(MsgType::RefineryDamage).u8(m.refinery).u8(m.place).u8(m.damage).data();
}
std::optional<RefineryDamage> decodeRefineryDamage(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryDamage m;
  m.refinery = r.u8();
  m.place = r.u8();
  m.damage = r.u8();
  if (r.type() != MsgType::RefineryDamage || !r.complete() || m.damage == 0) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryState& m) {
  Writer w(MsgType::RefineryState);
  w.u8(m.refinery).u8(m.owner).u8(m.city).str(m.name).i32(m.account).u8(m.autoTransport).u8(uint8_t(m.places.size()));
  for (const auto& p : m.places) w.u8(p.level).u32(p.damage).u32(p.ageS);
  w.str(m.refName);
  return w.data();
}
std::optional<RefineryState> decodeRefineryState(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryState m;
  m.refinery = r.u8();
  m.owner = r.u8();
  m.city = r.u8();
  m.name = r.str(32);
  m.account = r.i32();
  m.autoTransport = r.u8();
  const uint8_t n = r.u8();
  for (uint8_t i = 0; i < n; ++i) {
    RefineryState::Place p;
    p.level = r.u8();
    p.damage = r.u32();
    p.ageS = r.u32();
    if (p.level > 5) return std::nullopt;
    m.places.push_back(p);
  }
  m.refName = r.str(32);
  if (r.type() != MsgType::RefineryState || !r.complete() || m.owner > 3 || m.city > 6) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const RefineryOwnerAction& m) {
  return Writer(MsgType::RefineryOwnerAction).u8(m.refinery).u8(m.action).u8(m.value).data();
}
std::optional<RefineryOwnerAction> decodeRefineryOwnerAction(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryOwnerAction m;
  m.refinery = r.u8();
  m.action = r.u8();
  m.value = r.u8();
  if (r.type() != MsgType::RefineryOwnerAction || !r.complete() || m.action > 2 || m.value > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryPost& m) {
  return Writer(MsgType::RefineryPost).u8(m.refinery).str(m.text).data();
}
std::optional<RefineryPost> decodeRefineryPost(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryPost m;
  m.refinery = r.u8();
  m.text = r.str(255);  // FUN_004ad060: strncpy 0xFF
  if (r.type() != MsgType::RefineryPost || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryMailbox& m) {
  Writer w(MsgType::RefineryMailbox);
  w.u8(m.refinery).u8(m.request ? 1 : 0).u8(uint8_t(std::min<size_t>(m.lines.size(), 255)));
  for (size_t i = 0; i < m.lines.size() && i < 255; ++i) w.i64(m.lines[i].time).str(m.lines[i].name).str(m.lines[i].text);
  return w.data();
}
std::optional<RefineryMailbox> decodeRefineryMailbox(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryMailbox m;
  m.refinery = r.u8();
  const uint8_t req = r.u8();
  m.request = req != 0;
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) {
    RefineryMailbox::Line l;
    l.time = r.i64();
    l.name = r.str(32);
    l.text = r.str(255);
    m.lines.push_back(std::move(l));
  }
  if (r.type() != MsgType::RefineryMailbox || !r.complete() || req > 1 || (m.request && n)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryReport& m) {
  Writer w(MsgType::RefineryReport);
  w.u8(m.refinery).str(m.subject).u8(uint8_t(std::min<size_t>(m.times.size(), 255)));
  for (size_t i = 0; i < m.times.size() && i < 255; ++i) w.i64(m.times[i]);
  return w.data();
}
std::optional<RefineryReport> decodeRefineryReport(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryReport m;
  m.refinery = r.u8();
  m.subject = r.str(64);  // FUN_004adb20: strncpy 0x40
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) m.times.push_back(r.i64());
  if (r.type() != MsgType::RefineryReport || !r.complete()) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const RefineryVisit& m) {
  return Writer(MsgType::RefineryVisit).u8(m.refinery).u8(m.in).data();
}
std::optional<RefineryVisit> decodeRefineryVisit(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryVisit m;
  m.refinery = r.u8();
  m.in = r.u8();
  if (r.type() != MsgType::RefineryVisit || !r.complete() || m.in > 1) return std::nullopt;
  return m;
}
namespace {
void putEntries(Writer& w, const std::vector<FactoryEntry>& v) {
  const size_t n = std::min<size_t>(v.size(), 255);
  w.u8(uint8_t(n));
  for (size_t i = 0; i < n; ++i) w.u16(uint16_t(v[i].item)).u8(uint8_t(v[i].count)).u8(uint8_t(v[i].mask));
}
std::vector<FactoryEntry> getEntries(Reader& r) {
  std::vector<FactoryEntry> v;
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) {
    FactoryEntry e;
    e.item = r.u16();
    e.count = r.u8();
    e.mask = r.u8();
    v.push_back(e);
  }
  return v;
}
bool entriesOk(const std::vector<FactoryEntry>& v) {
  for (const FactoryEntry& e : v)
    if (e.count <= 0 || e.count > 72 || e.mask > 0x3F) return false;  // store 72 pieces (0x48), six levels
  return v.size() <= 72;
}
bool regulatorsOk(const int16_t* v) {
  for (int i = 0; i < 4; ++i)
    if (v[i] < -100 || v[i] > 999) return false;  // FUN_004faa50: -100..999 %
  return true;
}
}  // namespace
std::vector<uint8_t> encode(const RefinerySellInfo& m) {
  Writer w(MsgType::RefinerySellInfo);
  w.u8(m.refinery).u8(m.cityOwned).i32(m.account).i32(m.total);
  for (int16_t v : m.regulators) w.u16(uint16_t(v));
  putEntries(w, m.produced);
  return w.data();
}
std::optional<RefinerySellInfo> decodeRefinerySellInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefinerySellInfo m;
  m.refinery = r.u8();
  m.cityOwned = r.u8();
  m.account = r.i32();
  m.total = r.i32();
  for (int16_t& v : m.regulators) v = int16_t(r.u16());
  m.produced = getEntries(r);
  if (r.type() != MsgType::RefinerySellInfo || !r.complete() || m.cityOwned > 1 || m.account < 0 || m.total < 0 ||
      !regulatorsOk(m.regulators) || !entriesOk(m.produced))
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryRegulators& m) {
  Writer w(MsgType::RefineryRegulators);
  w.u8(m.refinery);
  for (int16_t v : m.regulators) w.u16(uint16_t(v));
  return w.data();
}
std::optional<RefineryRegulators> decodeRefineryRegulators(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryRegulators m;
  m.refinery = r.u8();
  for (int16_t& v : m.regulators) v = int16_t(r.u16());
  if (r.type() != MsgType::RefineryRegulators || !r.complete() || !regulatorsOk(m.regulators)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryGoods& m) {
  return Writer(MsgType::RefineryGoods).u8(m.refinery).u8(m.op).u8(m.bay).u8(m.all).u16(m.item).u16(uint16_t(m.field))
      .data();
}
std::optional<RefineryGoods> decodeRefineryGoods(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryGoods m;
  m.refinery = r.u8();
  m.op = r.u8();
  m.bay = r.u8();
  m.all = r.u8();
  m.item = r.u16();
  m.field = int16_t(r.u16());
  if (r.type() != MsgType::RefineryGoods || !r.complete() || m.op > 6 || m.all > 1 || m.field < -1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryStock& m) {
  Writer w(MsgType::RefineryStock);
  w.u8(m.refinery).u8(m.request ? 1 : 0).i32(m.total);
  for (int16_t v : m.regulators) w.u16(uint16_t(v));
  const size_t n = std::min<size_t>(m.goods.size(), 255);
  w.u8(uint8_t(n));
  for (size_t i = 0; i < n; ++i) w.u16(uint16_t(m.goods[i].first)).u16(uint16_t(m.goods[i].second));
  w.u8(m.autoProduction);
  for (int32_t v : m.points) w.i32(v);
  putEntries(w, m.queue);
  putEntries(w, m.produced);
  return w.data();
}
std::optional<RefineryStock> decodeRefineryStock(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryStock m;
  m.refinery = r.u8();
  const uint8_t req = r.u8();
  m.request = req != 0;
  m.total = r.i32();
  for (int16_t& v : m.regulators) v = int16_t(r.u16());
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) {
    const int id = r.u16(), units = r.u16();
    m.goods.push_back({id, units});
  }
  m.autoProduction = r.u8();
  for (int32_t& v : m.points) v = r.i32();
  m.queue = getEntries(r);
  m.produced = getEntries(r);
  if (r.type() != MsgType::RefineryStock || !r.complete() || req > 1 ||
      (m.request && (n || !m.queue.empty() || !m.produced.empty())) || m.total < 0 || !regulatorsOk(m.regulators) ||
      m.autoProduction > 1 || !entriesOk(m.queue) || !entriesOk(m.produced))
    return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const RefineryQueue& m) {
  Writer w(MsgType::RefineryQueue);
  w.u8(m.refinery);
  putEntries(w, m.orders);
  return w.data();
}
std::optional<RefineryQueue> decodeRefineryQueue(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryQueue m;
  m.refinery = r.u8();
  m.orders = getEntries(r);
  if (r.type() != MsgType::RefineryQueue || !r.complete() || !entriesOk(m.orders)) return std::nullopt;
  return m;
}
bool CameraEntry::operator==(const CameraEntry& o) const {
  return name == o.name && x == o.x && y == o.y && z == o.z && yaw == o.yaw && pitch == o.pitch && time == o.time &&
         std::equal(rows, rows + 9, o.rows);
}
std::vector<uint8_t> encode(const Camera& m) {
  Writer w(MsgType::Camera);
  w.u8(m.kind).u8(uint8_t(std::min<size_t>(m.cameras.size(), 255)));
  for (size_t i = 0; i < m.cameras.size() && i < 255; ++i) {
    const CameraEntry& e = m.cameras[i];
    w.str(e.name).i32(e.x).i32(e.y).i32(e.z).u16(uint16_t(e.yaw)).u16(uint16_t(e.pitch));
    for (int16_t r : e.rows) w.u16(uint16_t(r));
    w.i64(e.time);
  }
  return w.data();
}
std::optional<Camera> decodeCamera(const std::vector<uint8_t>& d) {
  Reader r(d);
  Camera m;
  m.kind = r.u8();
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) {
    CameraEntry e;
    e.name = r.str(30);  // FUN_004ae9f0: strncpy 0x1E
    e.x = r.i32();
    e.y = r.i32();
    e.z = r.i32();
    e.yaw = int16_t(r.u16());
    e.pitch = int16_t(r.u16());
    for (int16_t& v : e.rows) v = int16_t(r.u16());
    e.time = r.i64();
    m.cameras.push_back(std::move(e));
  }
  if (r.type() != MsgType::Camera || !r.complete() || m.kind > 2 || (m.kind < 2 && n != 1)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const UpgradeLicence& m) {
  return Writer(MsgType::UpgradeLicence).u8(m.bits).u8(m.city).data();
}
std::optional<UpgradeLicence> decodeUpgradeLicence(const std::vector<uint8_t>& d) {
  Reader r(d);
  UpgradeLicence m;
  m.bits = r.u8();
  m.city = r.u8();
  if (r.type() != MsgType::UpgradeLicence || !r.complete() || m.bits > 0x3F || m.city > 6) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Purchase& m) {
  return Writer(MsgType::Purchase).u8(m.kind).u8(m.city).u16(uint16_t(m.slot)).i32(m.level).i32(m.x).i32(m.z).data();
}
std::optional<Purchase> decodePurchase(const std::vector<uint8_t>& d) {
  Reader r(d);
  Purchase m;
  m.kind = r.u8();
  m.city = r.u8();
  m.slot = int16_t(r.u16());
  m.level = r.i32();
  m.x = r.i32();
  m.z = r.i32();
  if (r.type() != MsgType::Purchase || !r.complete() || m.kind < 1 || m.kind > 5 || m.city > 6) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TransportReport& m) {
  return Writer(MsgType::TransportReport).u8(m.kind).u16(m.id).u8(m.refinery).u8(m.city).i32(m.value).u32(m.mine).data();
}
std::optional<TransportReport> decodeTransportReport(const std::vector<uint8_t>& d) {
  Reader r(d);
  TransportReport m;
  m.kind = r.u8();
  m.id = r.u16();
  m.refinery = r.u8();
  m.city = r.u8();
  m.value = r.i32();
  m.mine = r.u32();
  if (r.type() != MsgType::TransportReport || !r.complete() || m.kind > 5) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TransportInfo& m) {
  Writer w(MsgType::TransportInfo);
  w.u8(m.kind).u16(m.id).u8(m.refinery).u8(m.city).u8(m.flags).u32(m.ageMs).str(m.name.substr(0, 32));
  const size_t n = std::min<size_t>(m.goods.size(), 255);
  w.u8(uint8_t(n));
  for (size_t i = 0; i < n; ++i) w.u16(uint16_t(m.goods[i].first)).u16(uint16_t(m.goods[i].second));
  return w.data();
}
std::optional<TransportInfo> decodeTransportInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  TransportInfo m;
  m.kind = r.u8();
  m.id = r.u16();
  m.refinery = r.u8();
  m.city = r.u8();
  m.flags = r.u8();
  m.ageMs = r.u32();
  m.name = r.str();
  const uint8_t n = r.u8();
  for (int i = 0; i < n && !r.fail(); ++i) {
    const int id = r.u16(), units = r.u16();
    m.goods.push_back({id, units});
  }
  if (r.type() != MsgType::TransportInfo || !r.complete() || m.kind > 5 || m.name.size() > 32 || (n && m.kind != 5))
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const MoneyTransfer& m) {
  return Writer(MsgType::MoneyTransfer).u8(m.result).i32(m.amount).str(m.name).data();
}
std::optional<MoneyTransfer> decodeMoneyTransfer(const std::vector<uint8_t>& d) {
  Reader r(d);
  MoneyTransfer m;
  m.result = r.u8();
  m.amount = r.i32();
  m.name = r.str(32);  // FUN_004ac6e0: strncpy 0x20
  if (r.type() != MsgType::MoneyTransfer || !r.complete() || m.result > 2) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const RefineryRepair& m) {
  return Writer(MsgType::RefineryRepair).u8(m.refinery).u8(m.place).u8(m.kind).data();
}
std::optional<RefineryRepair> decodeRefineryRepair(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryRepair m;
  m.refinery = r.u8();
  m.place = r.u8();
  m.kind = r.u8();
  if (r.type() != MsgType::RefineryRepair || !r.complete() || m.kind > 2) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryAlarm& m) { return Writer(MsgType::RefineryAlarm).u8(m.refinery).data(); }
std::optional<RefineryAlarm> decodeRefineryAlarm(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryAlarm m;
  m.refinery = r.u8();
  if (r.type() != MsgType::RefineryAlarm || !r.complete()) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const RefineryAccount& m) {
  return Writer(MsgType::RefineryAccount).u8(m.refinery).u8(m.kind).i32(m.amount).data();
}
std::optional<RefineryAccount> decodeRefineryAccount(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryAccount m;
  m.refinery = r.u8();
  m.kind = r.u8();
  m.amount = r.i32();
  if (r.type() != MsgType::RefineryAccount || !r.complete() || m.kind > 2 || (m.kind == 1 && m.amount < 0))
    return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const WarFlags& m) {
  Writer w(MsgType::WarFlags);
  for (const auto& row : m.war)
    for (uint8_t v : row) w.u8(v);
  return w.data();
}
std::optional<WarFlags> decodeWarFlags(const std::vector<uint8_t>& d) {
  Reader r(d);
  WarFlags m;
  for (auto& row : m.war)
    for (uint8_t& v : row) {
      v = r.u8();
      if (v > 1) return std::nullopt;
    }
  if (r.type() != MsgType::WarFlags || !r.complete()) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const CityMission& m) {
  return Writer(MsgType::CityMission).u8(m.city).u8(m.item).u8(m.done).i32(m.amount).i32(m.price).data();
}
std::optional<CityMission> decodeCityMission(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityMission m;
  m.city = r.u8();
  m.item = r.u8();
  m.done = r.u8();
  m.amount = r.i32();
  m.price = r.i32();
  if (r.type() != MsgType::CityMission || !r.complete() || m.city < 1 || m.city > 6 || m.item == 0 || m.done > 1)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const ScoreEvent& m) {
  return Writer(MsgType::ScoreEvent).u8(m.event).u8(m.expel ? 1 : 0).u16(m.index).data();
}
std::optional<ScoreEvent> decodeScoreEvent(const std::vector<uint8_t>& d) {
  Reader r(d);
  ScoreEvent m;
  m.event = r.u8();
  const uint8_t ex = r.u8();
  m.index = r.u16();
  m.expel = ex == 1;
  // the original server: event > 0x1E -> "GetAction" + InvalidNetworkMessage
  if (r.type() != MsgType::ScoreEvent || !r.complete() || m.event > 0x1E || ex > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Score& m) { return Writer(MsgType::Score).i32(m.score).data(); }
std::optional<Score> decodeScore(const std::vector<uint8_t>& d) {
  Reader r(d);
  Score m;
  m.score = r.i32();
  if (r.type() != MsgType::Score || !r.complete() || m.score < 0) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const SalaryRequest& m) { return Writer(MsgType::SalaryRequest).u32(m.hours).data(); }
std::optional<SalaryRequest> decodeSalaryRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  SalaryRequest m;
  m.hours = r.u32();
  if (r.type() != MsgType::SalaryRequest || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Money& m) {
  return Writer(MsgType::Money).u8(m.source).u8(m.kind).i32(m.amount).i64(m.time).str(m.name).data();
}
std::optional<Money> decodeMoney(const std::vector<uint8_t>& d) {
  Reader r(d);
  Money m;
  m.source = r.u8();
  m.kind = r.u8();
  m.amount = r.i32();
  m.time = r.i64();
  m.name = r.str(32);
  if (r.type() != MsgType::Money || !r.complete() || (m.source != 0x25 && m.source != 0xA5)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encodeCargoRequest() { return Writer(MsgType::CargoRequest).data(); }
std::vector<uint8_t> encode(const KeyAdd& m) { return Writer(MsgType::KeyAdd).raw(m.device).data(); }
std::optional<KeyAdd> decodeKeyAdd(const std::vector<uint8_t>& d) {
  Reader r(d);
  KeyAdd m;
  r.raw(m.device);
  if (r.type() != MsgType::KeyAdd || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encodeScoresRequest() { return Writer(MsgType::ScoresRequest).data(); }
std::vector<uint8_t> encodeMissionsRequest() { return Writer(MsgType::MissionsRequest).data(); }

std::vector<uint8_t> encode(const TowerFire& m) {
  return Writer(MsgType::TowerFire).u8(m.refinery).u8(m.place).u16(m.target).u8(m.upgrades).u8(m.last).data();
}
std::optional<TowerFire> decodeTowerFire(const std::vector<uint8_t>& d) {
  Reader r(d);
  TowerFire m;
  m.refinery = r.u8();
  m.place = r.u8();
  m.target = r.u16();
  m.upgrades = r.u8();
  m.last = r.u8();
  if (r.type() != MsgType::TowerFire || !r.complete() || m.last > 1 || m.upgrades > 0x3F) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TowerKill& m) { return Writer(MsgType::TowerKill).u8(m.refinery).u16(m.victim).data(); }
std::optional<TowerKill> decodeTowerKill(const std::vector<uint8_t>& d) {
  Reader r(d);
  TowerKill m;
  m.refinery = r.u8();
  m.victim = r.u16();
  if (r.type() != MsgType::TowerKill || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceFire& m) {
  Writer w(MsgType::PoliceFire);
  w.u8(m.city).u8(m.boat).u16(m.target);
  for (int32_t p : m.pos) w.i32(p);
  for (int16_t v : m.dir) w.u16(static_cast<uint16_t>(v));
  return w.data();
}
std::optional<PoliceFire> decodePoliceFire(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceFire m;
  m.city = r.u8();
  m.boat = r.u8();
  m.target = r.u16();
  for (auto& p : m.pos) p = r.i32();
  for (auto& v : m.dir) v = static_cast<int16_t>(r.u16());
  if (r.type() != MsgType::PoliceFire || !r.complete() || m.city < 1 || m.city > 4 || m.boat > 7) return std::nullopt;
  for (int16_t v : m.dir)
    if (v < -1100 || v > 1100) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const EnvHit& m) {
  return Writer(MsgType::EnvHit).u8(m.source).u8(m.ref).u8(m.kind).u8(m.zone).u8(m.amount).data();
}
std::optional<EnvHit> decodeEnvHit(const std::vector<uint8_t>& d) {
  Reader r(d);
  EnvHit m;
  m.source = r.u8();
  m.ref = r.u8();
  m.kind = r.u8();
  m.zone = r.u8();
  m.amount = r.u8();
  if (r.type() != MsgType::EnvHit || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryName& m) {
  return Writer(MsgType::RefineryName).u8(m.refinery).u8(m.result).str(m.name).data();
}
std::optional<RefineryName> decodeRefineryName(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryName m;
  m.refinery = r.u8();
  m.result = r.u8();
  m.name = r.str(32);  // FUN_004ad480: strncpy 0x20
  if (r.type() != MsgType::RefineryName || !r.complete() || m.result > 2) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const RefineryUpgradePrices& m) {
  Writer w(MsgType::RefineryUpgradePrices);
  w.u8(m.refinery);
  for (int32_t v : m.prices) w.i32(v);
  return w.data();
}
std::optional<RefineryUpgradePrices> decodeRefineryUpgradePrices(const std::vector<uint8_t>& d) {
  Reader r(d);
  RefineryUpgradePrices m;
  m.refinery = r.u8();
  bool ok = true;
  for (int32_t& v : m.prices) { v = r.i32(); ok = ok && v >= 0 && v <= kMaxUpgradePrice; }
  if (r.type() != MsgType::RefineryUpgradePrices || !r.complete() || !ok) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const ChatChannel& m) { return Writer(MsgType::ChatChannel).u8(m.slot).u16(m.channel).data(); }
std::vector<uint8_t> encode(const ChatSay& m) { return Writer(MsgType::ChatSay).u16(m.channel).str(m.text).data(); }
std::vector<uint8_t> encode(const ChatRelay& m) {
  return Writer(MsgType::ChatRelay).u16(m.channel).u16(m.station).str(m.name).str(m.text).data();
}
std::optional<ChatChannel> decodeChatChannel(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatChannel m;
  m.slot = r.u8();
  m.channel = r.u16();
  if (r.type() != MsgType::ChatChannel || !r.complete() || m.slot > 5) return std::nullopt;  // GetNumber() <= 5
  return m;
}
std::vector<uint8_t> encode(const ChatFind& m) { return Writer(MsgType::ChatFind).str(m.name).data(); }
std::vector<uint8_t> encode(const ChatFound& m) { return Writer(MsgType::ChatFound).u16(m.station).data(); }
std::vector<uint8_t> encode(const ChatNotFound& m) { return Writer(MsgType::ChatNotFound).u8(m.busy).data(); }
std::vector<uint8_t> encode(const ChatPrivate& m) {
  return Writer(MsgType::ChatPrivate).u16(m.station).u8(m.kind).u16(m.room).str(m.name).data();
}
std::vector<uint8_t> encode(const ChatMember& m) {
  return Writer(MsgType::ChatMember).u16(m.station).u8(m.joined).str(m.name).data();
}
std::optional<ChatPrivate> decodeChatPrivate(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatPrivate m;
  m.station = r.u16();
  m.kind = r.u8();
  m.room = r.u16();
  m.name = r.str(kMaxNameLen);
  if (r.type() != MsgType::ChatPrivate || !r.complete() || m.kind > 7) return std::nullopt;  // byte 3 & 0x7F
  return m;
}
std::optional<ChatMember> decodeChatMember(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatMember m;
  m.station = r.u16();
  m.joined = r.u8();
  m.name = r.str(kMaxNameLen);
  if (r.type() != MsgType::ChatMember || !r.complete() || m.joined > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const ReportPlayer& m) {
  Writer w(MsgType::ReportPlayer);
  w.u16(m.station).str(m.about).str(m.subject).u16(uint16_t(m.lines.size()));
  for (const std::string& l : m.lines) w.str(l);
  return w.data();
}
std::optional<ReportPlayer> decodeReportPlayer(const std::vector<uint8_t>& d) {
  Reader r(d);
  ReportPlayer m;
  m.station = r.u16();
  m.about = r.str(kMaxNameLen);
  m.subject = r.str(64);  // EDIT 53 / 0x93 strncpy 0x40
  const uint16_t n = r.u16();
  if (n > 400) return std::nullopt;  // PlayerReport::kMaxLines
  for (uint16_t i = 0; i < n && !r.fail(); ++i) m.lines.push_back(r.str(300));  // PlayerReport::kMaxLine
  if (r.type() != MsgType::ReportPlayer || !r.complete()) return std::nullopt;
  return m;
}
std::optional<ChatFind> decodeChatFind(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatFind m;
  m.name = r.str(kMaxNameLen);  // FUN_004ae0c0: strncpy 0x20
  if (r.type() != MsgType::ChatFind || !r.complete() || m.name.empty()) return std::nullopt;
  return m;
}
std::optional<ChatFound> decodeChatFound(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatFound m;
  m.station = r.u16();
  if (r.type() != MsgType::ChatFound || !r.complete() || m.station == 0) return std::nullopt;
  return m;
}
std::optional<ChatNotFound> decodeChatNotFound(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatNotFound m;
  m.busy = r.u8();
  if (r.type() != MsgType::ChatNotFound || !r.complete() || m.busy > 1) return std::nullopt;
  return m;
}
std::optional<ChatSay> decodeChatSay(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatSay m;
  m.channel = r.u16();
  m.text = r.str(255);  // FUN_0041cef0: at most 255 characters
  if (r.type() != MsgType::ChatSay || !r.complete() || m.text.empty()) return std::nullopt;
  return m;
}
std::optional<ChatRelay> decodeChatRelay(const std::vector<uint8_t>& d) {
  Reader r(d);
  ChatRelay m;
  m.channel = r.u16();
  m.station = r.u16();
  m.name = r.str(32);
  m.text = r.str(255);
  if (r.type() != MsgType::ChatRelay || !r.complete() || m.text.empty()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const ScoreList& m) {
  Writer w(MsgType::ScoreList);
  const size_t n = std::min<size_t>(m.entries.size(), 10);
  w.u8(uint8_t(n));
  for (size_t i = 0; i < n; ++i) {
    const ScoreEntry& e = m.entries[i];
    w.str(e.name).u8(e.rank).u16(e.kills).u16(e.downed).u16(e.crashes).i32(e.points);
  }
  return w.data();
}
std::optional<ScoreList> decodeScoreList(const std::vector<uint8_t>& d) {
  Reader r(d);
  ScoreList m;
  const int n = r.u8();
  if (n > 10) return std::nullopt;
  for (int i = 0; i < n; ++i) {
    ScoreEntry e;
    e.name = r.str(32);  // the original server: strncpy of 0x20
    e.rank = r.u8();
    e.kills = r.u16();
    e.downed = r.u16();
    e.crashes = r.u16();
    e.points = r.i32();
    m.entries.push_back(std::move(e));
  }
  if (r.type() != MsgType::ScoreList || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Pickup& m) { return Writer(MsgType::Pickup).i64(m.key).u16(uint16_t(m.item)).data(); }
std::optional<Pickup> decodePickup(const std::vector<uint8_t>& d) {
  Reader r(d);
  Pickup m;
  m.key = r.i64();
  m.item = int16_t(r.u16());
  if (r.type() != MsgType::Pickup || !r.complete() || (m.key < 0 && m.item < 0)) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CityInfo& m) {
  Writer w(MsgType::CityInfo);
  for (int c = 1; c <= 4; ++c) w.i32(m.online[c]).i32(m.members[c]);
  return w.data();
}
std::optional<CityInfo> decodeCityInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  CityInfo m;
  for (int c = 1; c <= 4; ++c) {
    m.online[c] = r.i32();
    m.members[c] = r.i32();
    if (m.online[c] < 0 || m.members[c] < 0) return std::nullopt;
  }
  if (r.type() != MsgType::CityInfo || !r.complete()) return std::nullopt;
  return m;
}
int startCapital(const int32_t members[5], int city) {
  int n = 0;
  if (city >= 1 && city <= 4)
    for (int c = 1; c <= 4; ++c) n += members[city] < members[c];
  return (n * 5 + 20) * 1000;
}
std::vector<uint8_t> encode(const MineList& m) {
  Writer w(MsgType::Mines);
  const size_t n = std::min(m.mines.size(), kMaxMineInfos);
  w.u8(static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) {
    const MineInfo& e = m.mines[i];
    w.u32(e.id).u16(e.owner).u8(e.kind).i32(e.pos[0]).i32(e.pos[1]).i32(e.pos[2]).u8(e.flags);
  }
  return w.data();
}
std::optional<MineList> decodeMineList(const std::vector<uint8_t>& d) {
  Reader r(d);
  MineList m;
  const size_t n = r.u8();
  if (n > kMaxMineInfos) return std::nullopt;
  for (size_t i = 0; i < n && !r.fail(); ++i) {
    MineInfo e;
    e.id = r.u32();
    e.owner = r.u16();
    e.kind = r.u8();
    for (auto& p : e.pos) p = r.i32();
    e.flags = r.u8();
    if (e.kind > 2) return std::nullopt;
    m.mines.push_back(e);
  }
  if (r.type() != MsgType::Mines || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const MineGone& m) {
  return Writer(MsgType::MineGone).u32(m.id).i32(m.pos[0]).i32(m.pos[1]).i32(m.pos[2]).u8(m.exploded ? 1 : 0).data();
}
std::optional<MineGone> decodeMineGone(const std::vector<uint8_t>& d) {
  Reader r(d);
  MineGone m;
  m.id = r.u32();
  for (auto& p : m.pos) p = r.i32();
  const uint8_t e = r.u8();
  m.exploded = e != 0;
  if (r.type() != MsgType::MineGone || !r.complete() || e > 1) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const PlayerInfo& m) {
  return Writer(MsgType::PlayerInfo).u16(m.station).u8(m.city).u8(m.cityFlags).u8(m.beaconFlags).str(m.name).u8(m.rank)
      .data();
}
std::optional<PlayerInfo> decodePlayerInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  PlayerInfo m;
  m.station = r.u16();
  m.city = r.u8();
  m.cityFlags = r.u8();
  m.beaconFlags = r.u8();
  m.name = r.str(kMaxNameLen);
  m.rank = r.u8();
  if (r.type() != MsgType::PlayerInfo || !r.complete()) return std::nullopt;
  return m;
}

std::vector<uint8_t> encode(const Hits& m, bool taken) {
  Writer w(taken ? MsgType::HitsTaken : MsgType::Hits);
  const size_t n = std::min(m.entries.size(), kMaxHitEntries);
  w.u16(m.station).u8(static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) {
    const HitEntry& e = m.entries[i];
    w.u8(e.kind).u8(e.origin).u8(e.value).u8(e.amount);
  }
  if (taken) w.u32(m.seq);
  return w.data();
}
std::optional<Hits> decodeHits(const std::vector<uint8_t>& d, bool taken) {
  Reader r(d);
  Hits m;
  m.station = r.u16();
  const size_t n = r.u8();
  if (n == 0 || n > kMaxHitEntries) return std::nullopt;
  for (size_t i = 0; i < n && !r.fail(); ++i) {
    HitEntry e;
    e.kind = r.u8();
    e.origin = r.u8();
    e.value = r.u8();
    e.amount = r.u8();
    if (e.origin > 3 || e.value > 31) return std::nullopt;  // original: 3 bits of origin (0/0x40/0x80/0x20), 5 of value
    m.entries.push_back(e);
  }
  if (taken) m.seq = r.u32();
  if (r.type() != (taken ? MsgType::HitsTaken : MsgType::Hits) || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Destroyed& m) {
  return Writer(MsgType::Destroyed).u16(m.shooter).u8(m.cause).u8(m.city).data();
}
std::optional<Destroyed> decodeDestroyed(const std::vector<uint8_t>& d) {
  Reader r(d);
  Destroyed m;
  m.shooter = r.u16();
  m.cause = r.u8();
  m.city = r.u8();
  // original: cause bits 0..4 <= 21, city bits 5..7 <= 6, else invalid message
  if (r.type() != MsgType::Destroyed || !r.complete() || m.cause > CauseMax || m.city > 6) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const KillNotice& m) {
  return Writer(MsgType::KillNotice).u8(m.cause).u16(m.victim).u16(m.shooter).u8(m.city).str(m.victimName)
      .str(m.shooterName).data();
}
std::optional<KillNotice> decodeKillNotice(const std::vector<uint8_t>& d) {
  Reader r(d);
  KillNotice m;
  m.cause = r.u8();
  m.victim = r.u16();
  m.shooter = r.u16();
  m.city = r.u8();
  m.victimName = r.str(kMaxNameLen);
  m.shooterName = r.str(kMaxNameLen);
  if (r.type() != MsgType::KillNotice || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TeamScores& m) {
  Writer w(MsgType::TeamScores);
  for (const TeamScore& t : m.team) w.i32(t.losses).i32(t.kills).i32(t.crashes).i32(t.members);
  return w.data();
}
std::optional<TeamScores> decodeTeamScores(const std::vector<uint8_t>& d) {
  Reader r(d);
  TeamScores m;
  for (TeamScore& t : m.team) {
    t.losses = r.i32();
    t.kills = r.i32();
    t.crashes = r.i32();
    t.members = r.i32();
  }
  if (r.type() != MsgType::TeamScores || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const GameInfo& m) {
  return Writer(MsgType::GameInfo).u8(m.gameMode).u8(m.arena).i32(m.x0).i32(m.z0).i32(m.dx).i32(m.dz).data();
}
std::optional<GameInfo> decodeGameInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  GameInfo m;
  m.gameMode = r.u8();
  m.arena = r.u8();
  m.x0 = r.i32();
  m.z0 = r.i32();
  m.dx = r.i32();
  m.dz = r.i32();
  if (r.type() != MsgType::GameInfo || !r.complete()) return std::nullopt;
  return m;
}

bool validPlayerName(const std::string& name) {
  if (name.empty() || name.size() > kMaxNameLen) return false;
  if (name.front() == ' ' || name.back() == ' ') return false;
  for (unsigned char ch : name)
    if (ch < 0x20 || ch == 0x7F) return false;
  return true;
}

// ---- outposts ----
std::vector<uint8_t> encode(const OutpostInfo& m) {
  Writer w(MsgType::OutpostInfo);
  w.u8(m.outpost).u8(m.request ? 1 : 0);
  if (m.request) return w.data();
  w.u8(m.owner).u8(m.home).u8(uint8_t(m.platforms.size()));
  for (const OutpostPlatformInfo& p : m.platforms) w.u8(p.box).u8(p.damage).u8(p.playerCity).u8(p.rank).str(p.name);
  return w.data();
}
std::optional<OutpostInfo> decodeOutpostInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostInfo m;
  m.outpost = r.u8();
  const uint8_t req = r.u8();
  m.request = req == 1;
  bool ok = req <= 1 && m.outpost < 12;  // GetNumber() <= 0xB
  if (!m.request) {
    m.owner = r.u8();
    m.home = r.u8();
    const uint8_t n = r.u8();
    ok = ok && n <= kOutpostPlatforms && m.owner <= 6 && m.home <= 6;
    for (int i = 0; ok && i < n; ++i) {
      OutpostPlatformInfo p;
      p.box = r.u8();
      p.damage = r.u8();
      p.playerCity = r.u8();
      p.rank = r.u8();
      p.name = r.str(32);
      ok = p.box <= 6 && p.playerCity <= 6;
      m.platforms.push_back(p);
    }
  }
  if (r.type() != MsgType::OutpostInfo || !r.complete() || !ok) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const OutpostBox& m) {
  Writer w(MsgType::OutpostBox);
  w.u8(m.outpost).u8(m.platform).u8(m.city).u8(m.stage).u8(m.refused ? 1 : 0).u8(m.damage).u16(m.station);
  for (int32_t v : m.pos) w.i32(v);
  for (int16_t v : m.dir) w.u16(uint16_t(v));
  w.u8(m.playerCity).u8(m.rank).str(m.name);
  return w.data();
}
std::optional<OutpostBox> decodeOutpostBox(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostBox m;
  m.outpost = r.u8();
  m.platform = r.u8();
  m.city = r.u8();
  m.stage = r.u8();
  const uint8_t refused = r.u8();
  m.refused = refused == 1;
  m.damage = r.u8();
  m.station = r.u16();
  for (int32_t& v : m.pos) v = r.i32();
  for (int16_t& v : m.dir) v = int16_t(r.u16());
  m.playerCity = r.u8();
  m.rank = r.u8();
  m.name = r.str(32);
  // the original server: GetNumber <= 0xB, GetCity <= 6, GetPlatformNumber <= 7
  if (r.type() != MsgType::OutpostBox || !r.complete() || m.outpost > 11 || m.platform > 7 || m.city < 1 ||
      m.city > 6 || m.stage > 1 || refused > 1 || m.playerCity > 6)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const OutpostDamage& m) {
  return Writer(MsgType::OutpostDamage).u8(m.outpost).u8(m.platform).u8(m.damage).u8(m.destroyed ? 1 : 0).u16(m.shooter).data();
}
std::optional<OutpostDamage> decodeOutpostDamage(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostDamage m;
  m.outpost = r.u8();
  m.platform = r.u8();
  m.damage = r.u8();
  const uint8_t destroyed = r.u8();
  m.destroyed = destroyed == 1;
  m.shooter = r.u16();
  if (r.type() != MsgType::OutpostDamage || !r.complete() || m.outpost > 11 || m.platform > 7 || destroyed > 1)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const OutpostMission& m) {
  return Writer(MsgType::OutpostMission).u8(m.outpost).u8(m.city).u8(m.start ? 1 : 0).data();
}
std::optional<OutpostMission> decodeOutpostMission(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostMission m;
  m.outpost = r.u8();
  m.city = r.u8();
  const uint8_t start = r.u8();
  m.start = start == 1;
  if (r.type() != MsgType::OutpostMission || !r.complete() || m.outpost > 11 || m.city < 1 || m.city > 4 || start > 1)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceRequest& m) {
  return Writer(MsgType::PoliceRequest).u8(m.city).u8(m.mask).data();
}
std::optional<PoliceRequest> decodePoliceRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceRequest m;
  m.city = r.u8();
  m.mask = r.u8();
  if (r.type() != MsgType::PoliceRequest || !r.complete() || m.city < 1 || m.city > 4 || m.mask == 0)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceBoatState& m) {
  Writer w(MsgType::PoliceBoatState);
  w.u8(m.kind).u8(m.city).u8(m.boat).u8(m.state).u16(m.target);
  for (int32_t p : m.pos) w.i32(p);
  for (int16_t v : m.dir) w.u16(static_cast<uint16_t>(v));
  w.i64(m.time);
  return w.data();
}
std::optional<PoliceBoatState> decodePoliceBoatState(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceBoatState m;
  m.kind = r.u8();
  m.city = r.u8();
  m.boat = r.u8();
  m.state = r.u8();
  m.target = r.u16();
  for (auto& p : m.pos) p = r.i32();
  for (auto& v : m.dir) v = static_cast<int16_t>(r.u16());
  m.time = r.i64();
  if (r.type() != MsgType::PoliceBoatState || !r.complete() || m.kind > 2 || m.city < 1 || m.city > 4 || m.boat > 7 ||
      m.state > 4)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceLeave& m) { return Writer(MsgType::PoliceLeave).u8(m.city).u8(m.boat).data(); }
std::optional<PoliceLeave> decodePoliceLeave(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceLeave m;
  m.city = r.u8();
  m.boat = r.u8();
  if (r.type() != MsgType::PoliceLeave || !r.complete() || m.city < 1 || m.city > 4 || m.boat > 7) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceDamage& m) {
  return Writer(MsgType::PoliceDamage).u8(m.city).u8(m.boat).u8(m.damage).u8(m.mine ? 1 : 0).u8(m.band).u32(m.mineId).data();
}
std::optional<PoliceDamage> decodePoliceDamage(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceDamage m;
  m.city = r.u8();
  m.boat = r.u8();
  m.damage = r.u8();
  const uint8_t mine = r.u8();
  m.mine = mine == 1;
  m.band = r.u8();
  m.mineId = r.u32();
  if (r.type() != MsgType::PoliceDamage || !r.complete() || m.city < 1 || m.city > 4 || m.boat > 7 || mine > 1 ||
      m.band > 2 || (!m.mine && m.damage > 0x82))
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const PoliceDestroyed& m) {
  return Writer(MsgType::PoliceDestroyed).u8(m.city).u8(m.boat).u8(m.mine ? 1 : 0).u16(m.shooter).i64(m.time).data();
}
std::optional<PoliceDestroyed> decodePoliceDestroyed(const std::vector<uint8_t>& d) {
  Reader r(d);
  PoliceDestroyed m;
  m.city = r.u8();
  m.boat = r.u8();
  const uint8_t mine = r.u8();
  m.mine = mine == 1;
  m.shooter = r.u16();
  m.time = r.i64();
  if (r.type() != MsgType::PoliceDestroyed || !r.complete() || m.city < 1 || m.city > 4 || m.boat > 7 || mine > 1)
    return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const OutpostAlarm& m) { return Writer(MsgType::OutpostAlarm).u8(m.outpost).data(); }
std::optional<OutpostAlarm> decodeOutpostAlarm(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostAlarm m;
  m.outpost = r.u8();
  if (r.type() != MsgType::OutpostAlarm || !r.complete() || m.outpost > 11) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const OutpostPlayer& m) {
  return Writer(MsgType::OutpostPlayer).u8(m.outpost).u8(m.platform).u8(m.city).u8(m.rank).data();
}
std::optional<OutpostPlayer> decodeOutpostPlayer(const std::vector<uint8_t>& d) {
  Reader r(d);
  OutpostPlayer m;
  m.outpost = r.u8();
  m.platform = r.u8();
  m.city = r.u8();
  m.rank = r.u8();
  if (r.type() != MsgType::OutpostPlayer || !r.complete() || m.outpost > 11 || m.platform > 7 || m.city > 6)
    return std::nullopt;
  return m;
}

}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const AnimalAttack& m) {
  Writer w(MsgType::AnimalAttack);
  w.u8(m.kind).u16(m.animal).u16(m.station).i64(m.time);
  for (int k = 0; k < 3; ++k) w.i32(m.pos[k]);
  for (int k = 0; k < 3; ++k) w.u16(static_cast<uint16_t>(m.dir[k]));
  return w.u8(m.reason).data();
}
std::optional<AnimalAttack> decodeAnimalAttack(const std::vector<uint8_t>& d) {
  Reader r(d);
  AnimalAttack m;
  m.kind = r.u8();
  m.animal = r.u16();
  m.station = r.u16();
  m.time = r.i64();
  for (int k = 0; k < 3; ++k) m.pos[k] = r.i32();
  for (int k = 0; k < 3; ++k) m.dir[k] = static_cast<int16_t>(r.u16());
  m.reason = r.u8();
  if (r.type() != MsgType::AnimalAttack || !r.complete() || m.kind > 5 || m.reason > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const AnimalKilled& m) {
  Writer w(MsgType::AnimalKilled);
  w.u16(m.animal).u16(m.station).i64(m.time);
  for (int k = 0; k < 3; ++k) w.i32(m.pos[k]);
  for (int k = 0; k < 3; ++k) w.u16(static_cast<uint16_t>(m.dir[k]));
  for (int k = 0; k < 3; ++k) w.u16(static_cast<uint16_t>(m.up[k]));
  return w.u8(m.shredded ? 1 : 0).data();
}
std::optional<AnimalKilled> decodeAnimalKilled(const std::vector<uint8_t>& d) {
  Reader r(d);
  AnimalKilled m;
  m.animal = r.u16();
  m.station = r.u16();
  m.time = r.i64();
  for (int k = 0; k < 3; ++k) m.pos[k] = r.i32();
  for (int k = 0; k < 3; ++k) m.dir[k] = static_cast<int16_t>(r.u16());
  for (int k = 0; k < 3; ++k) m.up[k] = static_cast<int16_t>(r.u16());
  const uint8_t sh = r.u8();
  m.shredded = sh == 1;
  if (r.type() != MsgType::AnimalKilled || !r.complete() || sh > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const AnimalEvent& m) {
  return Writer(MsgType::AnimalEvent).u8(m.kind).u16(m.animal).u16(m.station).u16(m.value).i64(m.time).data();
}
std::optional<AnimalEvent> decodeAnimalEvent(const std::vector<uint8_t>& d) {
  Reader r(d);
  AnimalEvent m;
  m.kind = r.u8();
  m.animal = r.u16();
  m.station = r.u16();
  m.value = r.u16();
  m.time = r.i64();
  if (r.type() != MsgType::AnimalEvent || !r.complete() || m.kind > 2) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const AnimalSquare& m) { return Writer(MsgType::AnimalSquare).u16(m.first).data(); }
std::optional<AnimalSquare> decodeAnimalSquare(const std::vector<uint8_t>& d) {
  Reader r(d);
  AnimalSquare m;
  m.first = r.u16();
  if (r.type() != MsgType::AnimalSquare || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const AnimalSquareInfo& m) {
  Writer w(MsgType::AnimalSquareInfo);
  w.u16(m.first).i64(m.time);
  for (uint16_t a : m.ages) w.u16(a);
  return w.data();
}
std::optional<AnimalSquareInfo> decodeAnimalSquareInfo(const std::vector<uint8_t>& d) {
  Reader r(d);
  AnimalSquareInfo m;
  m.first = r.u16();
  m.time = r.i64();
  for (uint16_t& a : m.ages) a = r.u16();
  if (r.type() != MsgType::AnimalSquareInfo || !r.complete()) return std::nullopt;
  return m;
}
}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const TerrainCellsRequest& m) {
  return Writer(MsgType::TerrainCellsRequest).i32(m.pos[0]).i32(m.pos[1]).i32(m.pos[2]).data();
}
std::optional<TerrainCellsRequest> decodeTerrainCellsRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  TerrainCellsRequest m;
  for (int32_t& v : m.pos) v = r.i32();
  if (r.type() != MsgType::TerrainCellsRequest || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const TerrainCells& m) {
  Writer w(MsgType::TerrainCells);
  const size_t n = std::min(m.keys.size(), kMaxTerrainKeys);
  w.u8(m.area ? 1 : 0).i32(m.cx).i32(m.cz).u8(m.radius).u16(static_cast<uint16_t>(n));
  for (size_t i = 0; i < n; ++i) w.i64(m.keys[i]);
  return w.data();
}
std::optional<TerrainCells> decodeTerrainCells(const std::vector<uint8_t>& d) {
  Reader r(d);
  TerrainCells m;
  const uint8_t area = r.u8();
  m.area = area == 1;
  m.cx = r.i32();
  m.cz = r.i32();
  m.radius = r.u8();
  const uint16_t n = r.u16();
  if (n > kMaxTerrainKeys || area > 1) return std::nullopt;
  for (uint16_t i = 0; i < n; ++i) m.keys.push_back(r.i64());
  if (r.type() != MsgType::TerrainCells || !r.complete()) return std::nullopt;
  for (int64_t k : m.keys)
    if (k < 0) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const WeaponEffect& m) {
  return Writer(MsgType::WeaponEffect).u8(m.kind).u16(m.station).u16(m.value).data();
}
std::optional<WeaponEffect> decodeWeaponEffect(const std::vector<uint8_t>& d) {
  Reader r(d);
  WeaponEffect m;
  m.kind = r.u8();
  m.station = r.u16();
  m.value = r.u16();
  if (r.type() != MsgType::WeaponEffect || !r.complete() || m.kind > 2) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const DockFlight& m) {
  return Writer(MsgType::DockFlight).u16(m.station).u16(m.inst).u8(m.gate).data();
}
std::optional<DockFlight> decodeDockFlight(const std::vector<uint8_t>& d) {
  Reader r(d);
  DockFlight m;
  m.station = r.u16();
  m.inst = r.u16();
  m.gate = r.u8();
  if (r.type() != MsgType::DockFlight || !r.complete()) return std::nullopt;
  return m;
}
}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const CitySaracsRequest& m) { return Writer(MsgType::CitySaracsRequest).u8(m.city).data(); }
std::optional<CitySaracsRequest> decodeCitySaracsRequest(const std::vector<uint8_t>& d) {
  Reader r(d);
  CitySaracsRequest m;
  m.city = r.u8();
  if (r.type() != MsgType::CitySaracsRequest || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const CitySaracs& m) {
  Writer w(MsgType::CitySaracs);
  const size_t n = std::min(m.pos.size(), kMaxCitySaracs);
  w.u8(m.city).u8(m.last ? 1 : 0).u16(m.total).u16(m.inst).u8(m.gate).u8(static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) w.i32(m.pos[i][0]).i32(m.pos[i][1]).i32(m.pos[i][2]);
  return w.data();
}
std::optional<CitySaracs> decodeCitySaracs(const std::vector<uint8_t>& d) {
  Reader r(d);
  CitySaracs m;
  m.city = r.u8();
  const uint8_t last = r.u8();
  m.last = last == 1;
  m.total = r.u16();
  m.inst = r.u16();
  m.gate = r.u8();
  const uint8_t n = r.u8();
  if (n > kMaxCitySaracs || last > 1) return std::nullopt;
  for (uint8_t i = 0; i < n; ++i) m.pos.push_back({r.i32(), r.i32(), r.i32()});
  if (r.type() != MsgType::CitySaracs || !r.complete()) return std::nullopt;
  return m;
}
std::vector<uint8_t> encodeStartInfoDone() { return Writer(MsgType::StartInfoDone).data(); }
std::vector<uint8_t> encode(const LauncherShot& m) {
  Writer w(MsgType::LauncherShot);
  w.u16(m.station).u16(m.target).u8(m.type).u8(m.id).u8(m.stealth ? 1 : 0);
  for (int k = 0; k < 3; ++k) w.i32(m.pos[size_t(k)]);
  for (int k = 0; k < 3; ++k) w.u16(static_cast<uint16_t>(m.dir[size_t(k)]));
  return w.data();
}
std::optional<LauncherShot> decodeLauncherShot(const std::vector<uint8_t>& d) {
  Reader r(d);
  LauncherShot m;
  m.station = r.u16();
  m.target = r.u16();
  m.type = r.u8();
  m.id = r.u8();
  const uint8_t st = r.u8();
  m.stealth = st == 1;
  for (int k = 0; k < 3; ++k) m.pos[size_t(k)] = r.i32();
  for (int k = 0; k < 3; ++k) m.dir[size_t(k)] = static_cast<int16_t>(r.u16());
  if (r.type() != MsgType::LauncherShot || !r.complete() || st > 1) return std::nullopt;
  return m;
}
std::vector<uint8_t> encode(const Deposit& m) {
  Writer w(MsgType::Deposit);
  w.u8(m.kind).u32(m.id).u16(m.item);
  for (int k = 0; k < 3; ++k) w.i32(m.pos[size_t(k)]);
  w.i32(m.points).u16(m.home);
  return w.data();
}
std::optional<Deposit> decodeDeposit(const std::vector<uint8_t>& d) {
  Reader r(d);
  Deposit m;
  m.kind = r.u8();
  m.id = r.u32();
  m.item = r.u16();
  for (int k = 0; k < 3; ++k) m.pos[size_t(k)] = r.i32();
  m.points = r.i32();
  m.home = r.u16();
  if (r.type() != MsgType::Deposit || !r.complete() || m.kind > 1 || m.points < 0) return std::nullopt;
  return m;
}
}  // namespace sarac::net
