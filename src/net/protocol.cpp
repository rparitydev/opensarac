#include "net/protocol.h"
#include "core/math_constants.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace sarac::net {

std::vector<uint8_t> encode(const Hello& msg) {
  return Writer(MsgType::Hello).u32(msg.magic).u16(msg.version).str(msg.name).u8(msg.gameMode).u8(msg.arena).data();
}
std::vector<uint8_t> encode(const Welcome& msg) {
  return Writer(MsgType::Welcome)
      .u16(msg.station)
      .i64(msg.serverTime)
      .u8(msg.newPlayer ? 1 : 0)
      .u16(msg.kills)
      .u16(msg.downed)
      .u16(msg.crashes)
      .raw(msg.serverProof)
      .u8(msg.passwordChanged ? 1 : 0)
      .data();
}
std::vector<uint8_t> encode(const Reject& msg) {
  return Writer(MsgType::Reject).u8(static_cast<uint8_t>(msg.reason)).str(msg.text).data();
}
std::vector<uint8_t> encode(const AuthChallenge& msg) {
  return Writer(MsgType::AuthChallenge)
      .u8(msg.newAccount ? 1 : 0)
      .raw(msg.salt)
      .u32(msg.iterations)
      .raw(msg.serverNonce)
      .u32(msg.newIterations)
      .u8(msg.keyLogin ? 1 : 0)
      .raw(msg.serverEph)
      .data();
}
std::vector<uint8_t> encode(const AuthReply& msg) {
  const uint8_t kind = msg.keyLogin ? 2 : msg.newAccount ? 1 : 0;
  return Writer(MsgType::AuthReply)
      .u8(kind)
      .raw(msg.clientNonce)
      .raw(msg.proof)
      .raw(msg.serverKey)
      .u8(msg.change ? 1 : 0)
      .raw(msg.newSalt)
      .raw(msg.newStoredKey)
      .raw(msg.newServerKey)
      .raw(msg.clientEph)
      .raw(msg.device)
      .raw(msg.signature)
      .data();
}
std::vector<uint8_t> encode(const TimeRequest& msg) { return Writer(MsgType::TimeRequest).i64(msg.clientTime).data(); }
std::vector<uint8_t> encode(const TimeReply& msg) {
  return Writer(MsgType::TimeReply).i64(msg.clientTime).i64(msg.serverTime).data();
}
std::vector<uint8_t> encodeBye() { return Writer(MsgType::Bye).data(); }

std::optional<MsgType> peekType(const std::vector<uint8_t>& data) {
  if (data.size() < 2) return std::nullopt;
  return Reader(data).type();
}

std::optional<Hello> decodeHello(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Hello msg;
  msg.magic = reader.u32();
  msg.version = reader.u16();
  msg.name = reader.str(kMaxNameLen);
  msg.gameMode = reader.u8();
  msg.arena = reader.u8();
  if (reader.type() != MsgType::Hello || !reader.complete()) return std::nullopt;
  return msg;
}

std::optional<Welcome> decodeWelcome(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Welcome msg;
  msg.station = reader.u16();
  msg.serverTime = reader.i64();
  msg.newPlayer = reader.u8() != 0;
  msg.kills = reader.u16();
  msg.downed = reader.u16();
  msg.crashes = reader.u16();
  reader.raw(msg.serverProof);
  const uint8_t changed = reader.u8();
  msg.passwordChanged = changed == 1;
  if (reader.type() != MsgType::Welcome || !reader.complete() || changed > 1) return std::nullopt;
  return msg;
}

std::string versionRejectText(int protocol, const std::string& program, const std::string& downloadUrl) {
  std::string text = "protocol version " + std::to_string(protocol) + " (OpenSARAC " + program + ")";
  if (!downloadUrl.empty()) text += "; download: " + downloadUrl;
  return text;
}

std::optional<VersionReject> parseVersionReject(const std::string& text) {
  static const std::string kProto = "protocol version ", kProgram = "(OpenSARAC ", kDownload = "; download: ";
  const size_t protoAt = text.find(kProto);
  if (protoAt == std::string::npos) return std::nullopt;
  VersionReject reject;
  size_t cursor = protoAt + kProto.size();
  if (cursor >= text.size() || text[cursor] < '0' || text[cursor] > '9') return std::nullopt;
  while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9' && reject.protocol < 100000)
    reject.protocol = reject.protocol * 10 + (text[cursor++] - '0');
  if (const size_t programAt = text.find(kProgram, cursor); programAt != std::string::npos) {
    const size_t closeAt = text.find(')', programAt);
    if (closeAt != std::string::npos)
      reject.program =
          text.substr(programAt + kProgram.size(), std::min<size_t>(closeAt - programAt - kProgram.size(), 32));
  }
  for (char character : reject.program)  // a version number only: digits, dots, letters, '-' / '+'
    if (!std::isalnum(static_cast<unsigned char>(character)) && character != '.' && character != '-' &&
        character != '+')
      return std::nullopt;
  if (const size_t downloadAt = text.find(kDownload, cursor); downloadAt != std::string::npos) {
    std::string url = text.substr(downloadAt + kDownload.size());
    // shown to the player as it is: only a plain https address of reasonable length, printable ASCII without spaces
    bool plain = url.rfind("https://", 0) == 0 && url.size() <= 120;
    for (char character : url) plain = plain && character > ' ' && character < 0x7F;
    if (plain) reject.download = url;
  }
  return reject;
}

std::optional<Reject> decodeReject(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Reject msg;
  msg.reason = static_cast<RejectReason>(reader.u8());
  msg.text = reader.str(256);
  if (reader.type() != MsgType::Reject || !reader.complete()) return std::nullopt;
  return msg;
}

std::optional<AuthChallenge> decodeAuthChallenge(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AuthChallenge msg;
  const uint8_t kind = reader.u8();
  msg.newAccount = kind == 1;
  reader.raw(msg.salt);
  msg.iterations = reader.u32();
  reader.raw(msg.serverNonce);
  msg.newIterations = reader.u32();
  const uint8_t keys = reader.u8();
  msg.keyLogin = keys == 1;
  reader.raw(msg.serverEph);
  if (reader.type() != MsgType::AuthChallenge || !reader.complete() || kind > 1 || keys > 1) return std::nullopt;
  return msg;
}

std::optional<AuthReply> decodeAuthReply(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AuthReply msg;
  const uint8_t kind = reader.u8();
  msg.newAccount = kind == 1;
  msg.keyLogin = kind == 2;
  reader.raw(msg.clientNonce);
  reader.raw(msg.proof);
  reader.raw(msg.serverKey);
  const uint8_t change = reader.u8();
  msg.change = change == 1;
  reader.raw(msg.newSalt);
  reader.raw(msg.newStoredKey);
  reader.raw(msg.newServerKey);
  reader.raw(msg.clientEph);
  reader.raw(msg.device);
  reader.raw(msg.signature);
  if (reader.type() != MsgType::AuthReply || !reader.complete() || kind > 2 || change > 1 ||
      (msg.keyLogin && msg.change))
    return std::nullopt;
  return msg;
}

std::optional<TimeRequest> decodeTimeRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TimeRequest msg{reader.i64()};
  if (reader.type() != MsgType::TimeRequest || !reader.complete()) return std::nullopt;
  return msg;
}

std::optional<TimeReply> decodeTimeReply(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TimeReply msg;
  msg.clientTime = reader.i64();
  msg.serverTime = reader.i64();
  if (reader.type() != MsgType::TimeReply || !reader.complete()) return std::nullopt;
  return msg;
}

namespace {
void put(Writer& writer, const SubState& state) {
  writer.i64(state.netTime).i32(state.pos[0]).i32(state.pos[1]).i32(state.pos[2]);
  writer.u16(static_cast<uint16_t>(state.yaw))
      .u16(static_cast<uint16_t>(state.pitch))
      .u16(static_cast<uint16_t>(state.roll));
  for (int16_t component : state.vel) writer.u16(static_cast<uint16_t>(component));
  writer.u8(state.shipType).u32(state.flags).u16(state.towedBy).u8(state.noise).u8(state.remain);
  writer.u8(static_cast<uint8_t>(state.throttlePct)).u8(state.light);
  const size_t count = std::min(state.weapons.size(), kMaxWeaponEntries);
  writer.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i) {
    const WeaponEntry& weapon = state.weapons[i];
    writer.u8(toByte(weapon.type)).u8(weapon.id).i32(weapon.pos[0]).i32(weapon.pos[1]).i32(weapon.pos[2]);
    writer.u16(static_cast<uint16_t>(weapon.yaw))
        .u16(static_cast<uint16_t>(weapon.pitch))
        .u16(weapon.speed)
        .u16(weapon.maxSpeed);
    writer.u16(static_cast<uint16_t>(weapon.roll));
  }
  writer.u8(state.kingpin ? 1 : 0);
  if (const auto& kingpin = state.kingpin) {
    writer.u8(kingpin->id).u16(kingpin->target).u16(static_cast<uint16_t>(kingpin->speed)).u16(kingpin->dist);
    for (int16_t component : kingpin->fwd) writer.u16(static_cast<uint16_t>(component));
    for (int16_t component : kingpin->side) writer.u16(static_cast<uint16_t>(component));
  }
  const size_t ne = std::min(state.escorts.size(), kMaxEscorts);
  writer.u8(static_cast<uint8_t>(ne));
  for (size_t i = 0; i < ne; ++i) {
    const PoliceEscort& escort = state.escorts[i];
    writer.u8(escort.city).u8(escort.boat).i32(escort.pos[0]).i32(escort.pos[1]).i32(escort.pos[2]);
    for (int16_t component : escort.dir) writer.u16(static_cast<uint16_t>(component));
    writer.i64(escort.time);
  }
}
SubState get(Reader& reader) {
  SubState state;
  state.netTime = reader.i64();
  for (auto& coord : state.pos) coord = reader.i32();
  state.yaw = static_cast<int16_t>(reader.u16());
  state.pitch = static_cast<int16_t>(reader.u16());
  state.roll = static_cast<int16_t>(reader.u16());
  for (auto& component : state.vel) component = static_cast<int16_t>(reader.u16());
  state.shipType = reader.u8();
  state.flags = reader.u32();
  state.towedBy = reader.u16();
  state.noise = reader.u8();
  state.remain = reader.u8();
  state.throttlePct = static_cast<int8_t>(reader.u8());
  state.light = reader.u8();
  const size_t count = reader.u8();
  if (count > kMaxWeaponEntries) {  // too many: validState refuses the message
    state.weapons.assign(kMaxWeaponEntries + 1, {});
    return state;
  }
  for (size_t i = 0; i < count && !reader.fail(); ++i) {
    WeaponEntry weapon;
    weapon.type = WeaponType(reader.u8());  // checked in validState
    weapon.id = reader.u8();
    for (auto& coord : weapon.pos) coord = reader.i32();
    weapon.yaw = static_cast<int16_t>(reader.u16());
    weapon.pitch = static_cast<int16_t>(reader.u16());
    weapon.speed = reader.u16();
    weapon.maxSpeed = reader.u16();
    weapon.roll = static_cast<int16_t>(reader.u16());
    state.weapons.push_back(weapon);
  }
  const uint8_t hasKingpin = reader.u8();
  if (hasKingpin > 1) {  // validState refuses it
    state.kingpin = KingpinEntry{};
    return state;
  }
  if (hasKingpin) {
    KingpinEntry kingpin;
    kingpin.id = reader.u8();
    kingpin.target = reader.u16();
    kingpin.speed = static_cast<int16_t>(reader.u16());
    kingpin.dist = reader.u16();
    for (auto& component : kingpin.fwd) component = static_cast<int16_t>(reader.u16());
    for (auto& component : kingpin.side) component = static_cast<int16_t>(reader.u16());
    state.kingpin = kingpin;
  }
  const size_t ne = reader.u8();
  if (ne > kMaxEscorts) {  // validState refuses it
    state.escorts.assign(kMaxEscorts + 1, {});
    return state;
  }
  for (size_t i = 0; i < ne && !reader.fail(); ++i) {
    PoliceEscort escort;
    escort.city = reader.u8();
    escort.boat = reader.u8();
    for (auto& coord : escort.pos) coord = reader.i32();
    for (auto& component : escort.dir) component = static_cast<int16_t>(reader.u16());
    escort.time = reader.i64();
    state.escorts.push_back(escort);
  }
  return state;
}
bool validState(const SubState& state) {
  if (state.weapons.size() > kMaxWeaponEntries || (state.flags & ~SubState::kKnownFlags) || state.remain > 100)
    return false;
  if (state.throttlePct < -10 || state.throttlePct > 100 || state.light > 4) return false;
  for (const WeaponEntry& weapon : state.weapons)
    if (!validWeaponType(weapon.type) || weapon.id < 1 || weapon.id > 63) return false;
  if (state.kingpin &&
      (state.kingpin->id < 1 || state.kingpin->id > 63 || state.kingpin->speed < -1000 || state.kingpin->speed > 1000))
    return false;
  if (state.escorts.size() > kMaxEscorts) return false;
  for (const PoliceEscort& escort : state.escorts)
    if (escort.city < 1 || escort.city > 4 || escort.boat > 7) return false;
  return true;
}
std::optional<SubState> decodeState(const std::vector<uint8_t>& data, MsgType type) {
  Reader reader(data);
  SubState state = get(reader);
  if (reader.type() != type || !reader.complete() || !validState(state)) return std::nullopt;
  return state;
}
}  // namespace

int16_t packAngle(float rad) {
  double angle = std::fmod(static_cast<double>(rad), 2 * kPi);
  if (angle >= kPi) angle -= 2 * kPi;
  if (angle < -kPi) angle += 2 * kPi;
  return static_cast<int16_t>(std::clamp(std::lround(angle * 32768.0 / kPi), -32768L, 32767L));
}
float unpackAngle(int16_t packed) { return static_cast<float>(packed * kPi / 32768.0); }

std::vector<uint8_t> encode(const SubState& msg) {
  Writer writer(MsgType::SubState);
  put(writer, msg);
  return writer.data();
}
std::vector<uint8_t> encodeCorrection(const SubState& msg) {
  Writer writer(MsgType::Correction);
  put(writer, msg);
  return writer.data();
}
std::vector<uint8_t> encode(const Sightings& msg) {
  Writer writer(MsgType::Sightings);
  writer.u8(static_cast<uint8_t>(std::min(msg.subs.size(), kMaxSightings)));
  for (size_t i = 0; i < msg.subs.size() && i < kMaxSightings; ++i) {
    writer.u16(msg.subs[i].station);
    put(writer, msg.subs[i].state);
  }
  return writer.data();
}
std::optional<SubState> decodeSubState(const std::vector<uint8_t>& data) {
  return decodeState(data, MsgType::SubState);
}
std::optional<SubState> decodeCorrection(const std::vector<uint8_t>& data) {
  return decodeState(data, MsgType::Correction);
}
std::optional<Sightings> decodeSightings(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Sightings msg;
  const size_t count = reader.u8();
  if (count > kMaxSightings) return std::nullopt;
  for (size_t i = 0; i < count && !reader.fail(); ++i) {
    Sighting sighting;
    sighting.station = reader.u16();
    sighting.state = get(reader);
    if (!validState(sighting.state)) return std::nullopt;
    msg.subs.push_back(sighting);
  }
  if (reader.type() != MsgType::Sightings || !reader.complete()) return std::nullopt;
  return msg;
}

bool validWeaponType(WeaponType type) {
  switch (type) {
    case WeaponType::LightTorpedo:
    case WeaponType::HeavyTorpedo:
    case WeaponType::Harpoon:
    case WeaponType::ShockTorpedo:
    case WeaponType::NetPackage:
    case WeaponType::Net: return true;
    default: return false;
  }
}

std::vector<uint8_t> encode(const WeaponEnded& msg) {
  Writer writer(MsgType::WeaponEnded);
  writer.u16(msg.station).u8(toByte(msg.type)).u8(msg.id).i32(msg.pos[0]).i32(msg.pos[1]).i32(msg.pos[2]);
  return writer.data();
}
std::optional<WeaponEnded> decodeWeaponEnded(const std::vector<uint8_t>& data) {
  Reader reader(data);
  WeaponEnded msg;
  msg.station = reader.u16();
  msg.type = WeaponType(reader.u8());
  msg.id = reader.u8();
  for (auto& coord : msg.pos) coord = reader.i32();
  if (reader.type() != MsgType::WeaponEnded || !reader.complete() || !validWeaponType(msg.type) || msg.id < 1 ||
      msg.id > 63)
    return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const MineLay& msg) {
  return Writer(MsgType::MineLay)
      .u8(msg.kind)
      .i32(msg.pos[0])
      .i32(msg.pos[1])
      .i32(msg.pos[2])
      .u16(static_cast<uint16_t>(msg.yaw))
      .u16(msg.hspeed)
      .u8(msg.damage)
      .u8(msg.flags)
      .data();
}
std::optional<MineLay> decodeMineLay(const std::vector<uint8_t>& data) {
  Reader reader(data);
  MineLay msg;
  msg.kind = reader.u8();
  for (auto& coord : msg.pos) coord = reader.i32();
  msg.yaw = static_cast<int16_t>(reader.u16());
  msg.hspeed = reader.u16();
  msg.damage = reader.u8();
  msg.flags = reader.u8();
  if (reader.type() != MsgType::MineLay || !reader.complete() || msg.kind > 2 || (msg.flags & ~7u)) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encodeMineIgnite() { return Writer(MsgType::MineIgnite).data(); }

std::vector<uint8_t> encode(const DockRequest& msg) {
  Writer writer(MsgType::DockRequest);
  writer.u16(msg.station).i32(msg.pos[0]).i32(msg.pos[1]).i32(msg.pos[2]);
  for (int16_t component : msg.fwd) writer.u16(static_cast<uint16_t>(component));
  for (int16_t component : msg.up) writer.u16(static_cast<uint16_t>(component));
  return writer.data();
}
std::optional<DockRequest> decodeDockRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  DockRequest msg;
  msg.station = reader.u16();
  for (auto& coord : msg.pos) coord = reader.i32();
  for (auto& component : msg.fwd) component = static_cast<int16_t>(reader.u16());
  for (auto& component : msg.up) component = static_cast<int16_t>(reader.u16());
  if (reader.type() != MsgType::DockRequest || !reader.complete()) return std::nullopt;
  for (int k = 0; k < 3; ++k)
    if (msg.fwd[k] < -1024 || msg.fwd[k] > 1024 || msg.up[k] < -1024 || msg.up[k] > 1024) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const DockAccept& msg) { return Writer(MsgType::DockAccept).u16(msg.station).data(); }
std::vector<uint8_t> encode(const DockRelease& msg) { return Writer(MsgType::DockRelease).u16(msg.station).data(); }
std::optional<DockAccept> decodeDockAccept(const std::vector<uint8_t>& data) {
  Reader reader(data);
  DockAccept msg{reader.u16()};
  if (reader.type() != MsgType::DockAccept || !reader.complete()) return std::nullopt;
  return msg;
}
std::optional<DockRelease> decodeDockRelease(const std::vector<uint8_t>& data) {
  Reader reader(data);
  DockRelease msg{reader.u16()};
  if (reader.type() != MsgType::DockRelease || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TowRequest& msg) { return Writer(MsgType::TowRequest).u16(msg.station).data(); }
std::vector<uint8_t> encode(const TowAnswer& msg) {
  return Writer(MsgType::TowAnswer).u16(msg.station).u8(msg.accept ? 1 : 0).data();
}
std::vector<uint8_t> encode(const TowRelease& msg) { return Writer(MsgType::TowRelease).u16(msg.station).data(); }
std::optional<TowRequest> decodeTowRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TowRequest msg{reader.u16()};
  if (reader.type() != MsgType::TowRequest || !reader.complete() || msg.station == 0) return std::nullopt;
  return msg;
}
std::optional<TowAnswer> decodeTowAnswer(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TowAnswer msg;
  msg.station = reader.u16();
  const uint8_t acceptByte = reader.u8();
  if (reader.type() != MsgType::TowAnswer || !reader.complete() || msg.station == 0 || acceptByte > 1)
    return std::nullopt;
  msg.accept = acceptByte == 1;
  return msg;
}
std::vector<uint8_t> encode(const CityEntered& msg) {
  return Writer(MsgType::CityEntered).u16(msg.station).u8(msg.city).data();
}
std::optional<CityEntered> decodeCityEntered(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityEntered msg;
  msg.station = reader.u16();
  msg.city = reader.u8();
  if (reader.type() != MsgType::CityEntered || !reader.complete() || msg.city < 1 || msg.city > 6) return std::nullopt;
  return msg;
}
std::optional<TowRelease> decodeTowRelease(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TowRelease msg{reader.u16()};
  if (reader.type() != MsgType::TowRelease || !reader.complete() || msg.station == 0) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CargoState& msg) {
  Writer writer(MsgType::CargoState);
  const size_t itemCount = std::min(msg.items.size(), kMaxCargoItems);
  writer.i32(msg.credits).u8(msg.shipClass).u8(static_cast<uint8_t>(itemCount));
  for (size_t i = 0; i < itemCount; ++i) {
    const CargoItem& item = msg.items[i];
    writer.u8(item.bay)
        .u8(item.state)
        .u16(static_cast<uint16_t>(item.id))
        .u16(static_cast<uint16_t>(item.ammo))
        .i32(item.fill)
        .i32(item.damage)
        .i32(item.packed)
        .u16(item.upgrades);
  }
  const size_t partCount = std::min(msg.ship.size(), kMaxShipParts);
  writer.u8(msg.hasShip ? 1 : 0).u8(static_cast<uint8_t>(partCount));
  for (size_t i = 0; i < partCount; ++i) {
    const ShipPartEntry& part = msg.ship[i];
    writer.u8(part.kind)
        .u8(part.slot)
        .u16(static_cast<uint16_t>(part.id))
        .i32(part.damage)
        .i32(part.fill)
        .u8(part.upgrades);
  }
  writer.u32(msg.hitsApplied);
  return writer.data();
}
std::optional<CargoState> decodeCargoState(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CargoState msg;
  msg.credits = reader.i32();
  msg.shipClass = reader.u8();
  const size_t itemCount = reader.u8();
  if (itemCount > kMaxCargoItems) return std::nullopt;
  for (size_t i = 0; i < itemCount && !reader.fail(); ++i) {
    CargoItem item;
    item.bay = reader.u8();
    item.state = reader.u8();
    item.id = static_cast<int16_t>(reader.u16());
    item.ammo = static_cast<int16_t>(reader.u16());
    item.fill = reader.i32();
    item.damage = reader.i32();
    item.packed = reader.i32();
    item.upgrades = reader.u16();
    if (item.state > 2 || item.id < 0) return std::nullopt;
    msg.items.push_back(item);
  }
  msg.hasShip = reader.u8() != 0;
  const size_t partCount = reader.u8();
  if (partCount > kMaxShipParts) return std::nullopt;
  for (size_t i = 0; i < partCount && !reader.fail(); ++i) {
    ShipPartEntry part;
    part.kind = reader.u8();
    part.slot = reader.u8();
    part.id = static_cast<int16_t>(reader.u16());
    part.damage = reader.i32();
    part.fill = reader.i32();
    part.upgrades = reader.u8();
    if (part.kind > 2) return std::nullopt;
    msg.ship.push_back(part);
  }
  msg.hitsApplied = reader.u32();
  if (reader.type() != MsgType::CargoState || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Trade& msg) {
  const CargoItem& item = msg.item;
  return Writer(MsgType::Trade)
      .u16(msg.station)
      .u8(msg.kind)
      .u8(msg.answer)
      .i32(msg.amount)
      .u8(item.bay)
      .u8(item.state)
      .u16(static_cast<uint16_t>(item.id))
      .u16(static_cast<uint16_t>(item.ammo))
      .i32(item.fill)
      .i32(item.damage)
      .i32(item.packed)
      .u16(item.upgrades)
      .data();
}
std::optional<Trade> decodeTrade(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Trade msg;
  msg.station = reader.u16();
  msg.kind = reader.u8();
  msg.answer = reader.u8();
  msg.amount = reader.i32();
  CargoItem& item = msg.item;
  item.bay = reader.u8();
  item.state = reader.u8();
  item.id = static_cast<int16_t>(reader.u16());
  item.ammo = static_cast<int16_t>(reader.u16());
  item.fill = reader.i32();
  item.damage = reader.i32();
  item.packed = reader.i32();
  item.upgrades = reader.u16();
  if (reader.type() != MsgType::Trade || !reader.complete() || msg.kind > 5 || item.state > 2) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CityPricesRequest& msg) {
  return Writer(MsgType::CityPricesRequest).u8(msg.city).data();
}
std::optional<CityPricesRequest> decodeCityPricesRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityPricesRequest msg;
  msg.city = reader.u8();
  if (reader.type() != MsgType::CityPricesRequest || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CityPrices& msg) {
  Writer writer(MsgType::CityPrices);
  writer.u8(msg.city);
  for (int k = 0; k < 4; ++k) writer.i32(msg.buy[size_t(k)]).i32(msg.sell[size_t(k)]);
  return writer.data();
}
std::optional<CityPrices> decodeCityPrices(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityPrices msg;
  msg.city = reader.u8();
  for (int k = 0; k < 4; ++k) {
    msg.buy[size_t(k)] = reader.i32();
    msg.sell[size_t(k)] = reader.i32();
  }
  if (reader.type() != MsgType::CityPrices || !reader.complete() || msg.city < 1 || msg.city > 6) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CityTrade& msg) {
  Writer writer(MsgType::CityTrade);
  writer.u8(msg.kind).u8(msg.city).u8(msg.outpost);
  for (int32_t part : msg.parts) writer.i32(part);
  writer.u16(uint16_t(msg.item))
      .u16(uint16_t(msg.slot))
      .u16(uint16_t(msg.ammo))
      .i32(msg.fill)
      .i32(msg.amount)
      .i32(msg.price);
  return writer.data();
}
std::optional<CityTrade> decodeCityTrade(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityTrade msg;
  msg.kind = reader.u8();
  msg.city = reader.u8();
  msg.outpost = reader.u8();
  for (int32_t& part : msg.parts) part = reader.i32();
  msg.item = int16_t(reader.u16());
  msg.slot = int16_t(reader.u16());
  msg.ammo = int16_t(reader.u16());
  msg.fill = reader.i32();
  msg.amount = reader.i32();
  msg.price = reader.i32();
  if (reader.type() != MsgType::CityTrade || !reader.complete() || msg.kind > 2 || msg.city < 1 || msg.city > 6 ||
      msg.outpost > 12)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryBox& msg) {
  return Writer(MsgType::RefineryBox).u8(msg.refinery).u8(msg.place).u8(msg.level).u8(msg.stage).u8(msg.refused).data();
}
std::optional<RefineryBox> decodeRefineryBox(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryBox msg;
  msg.refinery = reader.u8();
  msg.place = reader.u8();
  msg.level = reader.u8();
  msg.stage = reader.u8();
  const uint8_t refused = reader.u8();
  msg.refused = refused != 0;
  // the original server: GetLevel <= 5 (OpenSARAC: 1..5)
  if (reader.type() != MsgType::RefineryBox || !reader.complete() || msg.level < 1 || msg.level > 5 || msg.stage > 1 ||
      refused > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryDamage& msg) {
  return Writer(MsgType::RefineryDamage).u8(msg.refinery).u8(msg.place).u8(msg.damage).data();
}
std::optional<RefineryDamage> decodeRefineryDamage(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryDamage msg;
  msg.refinery = reader.u8();
  msg.place = reader.u8();
  msg.damage = reader.u8();
  if (reader.type() != MsgType::RefineryDamage || !reader.complete() || msg.damage == 0) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryState& msg) {
  Writer writer(MsgType::RefineryState);
  writer.u8(msg.refinery)
      .u8(msg.owner)
      .u8(msg.city)
      .str(msg.name)
      .i32(msg.account)
      .u8(msg.autoTransport)
      .u8(uint8_t(msg.places.size()));
  for (const auto& place : msg.places) writer.u8(place.level).u32(place.damage).u32(place.ageS);
  writer.str(msg.refName);
  return writer.data();
}
std::optional<RefineryState> decodeRefineryState(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryState msg;
  msg.refinery = reader.u8();
  msg.owner = reader.u8();
  msg.city = reader.u8();
  msg.name = reader.str(32);
  msg.account = reader.i32();
  msg.autoTransport = reader.u8();
  const uint8_t count = reader.u8();
  for (uint8_t i = 0; i < count; ++i) {
    RefineryState::Place place;
    place.level = reader.u8();
    place.damage = reader.u32();
    place.ageS = reader.u32();
    if (place.level > 5) return std::nullopt;
    msg.places.push_back(place);
  }
  msg.refName = reader.str(32);
  if (reader.type() != MsgType::RefineryState || !reader.complete() || msg.owner > 3 || msg.city > 6)
    return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const RefineryOwnerAction& msg) {
  return Writer(MsgType::RefineryOwnerAction).u8(msg.refinery).u8(msg.action).u8(msg.value).data();
}
std::optional<RefineryOwnerAction> decodeRefineryOwnerAction(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryOwnerAction msg;
  msg.refinery = reader.u8();
  msg.action = reader.u8();
  msg.value = reader.u8();
  if (reader.type() != MsgType::RefineryOwnerAction || !reader.complete() || msg.action > 2 || msg.value > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryPost& msg) {
  return Writer(MsgType::RefineryPost).u8(msg.refinery).str(msg.text).data();
}
std::optional<RefineryPost> decodeRefineryPost(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryPost msg;
  msg.refinery = reader.u8();
  msg.text = reader.str(255);  // FUN_004ad060: strncpy 0xFF
  if (reader.type() != MsgType::RefineryPost || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryMailbox& msg) {
  Writer writer(MsgType::RefineryMailbox);
  writer.u8(msg.refinery).u8(msg.request ? 1 : 0).u8(uint8_t(std::min<size_t>(msg.lines.size(), 255)));
  for (size_t i = 0; i < msg.lines.size() && i < 255; ++i)
    writer.i64(msg.lines[i].time).str(msg.lines[i].name).str(msg.lines[i].text);
  return writer.data();
}
std::optional<RefineryMailbox> decodeRefineryMailbox(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryMailbox msg;
  msg.refinery = reader.u8();
  const uint8_t req = reader.u8();
  msg.request = req != 0;
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) {
    RefineryMailbox::Line line;
    line.time = reader.i64();
    line.name = reader.str(32);
    line.text = reader.str(255);
    msg.lines.push_back(std::move(line));
  }
  if (reader.type() != MsgType::RefineryMailbox || !reader.complete() || req > 1 || (msg.request && count))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryReport& msg) {
  Writer writer(MsgType::RefineryReport);
  writer.u8(msg.refinery).str(msg.subject).u8(uint8_t(std::min<size_t>(msg.times.size(), 255)));
  for (size_t i = 0; i < msg.times.size() && i < 255; ++i) writer.i64(msg.times[i]);
  return writer.data();
}
std::optional<RefineryReport> decodeRefineryReport(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryReport msg;
  msg.refinery = reader.u8();
  msg.subject = reader.str(64);  // FUN_004adb20: strncpy 0x40
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) msg.times.push_back(reader.i64());
  if (reader.type() != MsgType::RefineryReport || !reader.complete()) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const RefineryVisit& msg) {
  return Writer(MsgType::RefineryVisit).u8(msg.refinery).u8(msg.in).data();
}
std::optional<RefineryVisit> decodeRefineryVisit(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryVisit msg;
  msg.refinery = reader.u8();
  msg.in = reader.u8();
  if (reader.type() != MsgType::RefineryVisit || !reader.complete() || msg.in > 1) return std::nullopt;
  return msg;
}
namespace {
void putEntries(Writer& writer, const std::vector<FactoryEntry>& entries) {
  const size_t count = std::min<size_t>(entries.size(), 255);
  writer.u8(uint8_t(count));
  for (size_t i = 0; i < count; ++i)
    writer.u16(uint16_t(entries[i].item)).u8(uint8_t(entries[i].count)).u8(uint8_t(entries[i].mask));
}
std::vector<FactoryEntry> getEntries(Reader& reader) {
  std::vector<FactoryEntry> entries;
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) {
    FactoryEntry entry;
    entry.item = reader.u16();
    entry.count = reader.u8();
    entry.mask = reader.u8();
    entries.push_back(entry);
  }
  return entries;
}
bool entriesOk(const std::vector<FactoryEntry>& entries) {
  for (const FactoryEntry& entry : entries)
    if (entry.count <= 0 || entry.count > 72 || entry.mask > 0x3F) return false;  // store 72 pieces (0x48), six levels
  return entries.size() <= 72;
}
bool regulatorsOk(const int16_t* regulators) {
  for (int i = 0; i < 4; ++i)
    if (regulators[i] < -100 || regulators[i] > 999) return false;  // FUN_004faa50: -100..999 %
  return true;
}
}  // namespace
std::vector<uint8_t> encode(const RefinerySellInfo& msg) {
  Writer writer(MsgType::RefinerySellInfo);
  writer.u8(msg.refinery).u8(msg.cityOwned).i32(msg.account).i32(msg.total);
  for (int16_t regulator : msg.regulators) writer.u16(uint16_t(regulator));
  putEntries(writer, msg.produced);
  return writer.data();
}
std::optional<RefinerySellInfo> decodeRefinerySellInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefinerySellInfo msg;
  msg.refinery = reader.u8();
  msg.cityOwned = reader.u8();
  msg.account = reader.i32();
  msg.total = reader.i32();
  for (int16_t& regulator : msg.regulators) regulator = int16_t(reader.u16());
  msg.produced = getEntries(reader);
  if (reader.type() != MsgType::RefinerySellInfo || !reader.complete() || msg.cityOwned > 1 || msg.account < 0 ||
      msg.total < 0 || !regulatorsOk(msg.regulators) || !entriesOk(msg.produced))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryRegulators& msg) {
  Writer writer(MsgType::RefineryRegulators);
  writer.u8(msg.refinery);
  for (int16_t regulator : msg.regulators) writer.u16(uint16_t(regulator));
  return writer.data();
}
std::optional<RefineryRegulators> decodeRefineryRegulators(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryRegulators msg;
  msg.refinery = reader.u8();
  for (int16_t& regulator : msg.regulators) regulator = int16_t(reader.u16());
  if (reader.type() != MsgType::RefineryRegulators || !reader.complete() || !regulatorsOk(msg.regulators))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryGoods& msg) {
  return Writer(MsgType::RefineryGoods)
      .u8(msg.refinery)
      .u8(msg.op)
      .u8(msg.bay)
      .u8(msg.all)
      .u16(msg.item)
      .u16(uint16_t(msg.field))
      .data();
}
std::optional<RefineryGoods> decodeRefineryGoods(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryGoods msg;
  msg.refinery = reader.u8();
  msg.op = reader.u8();
  msg.bay = reader.u8();
  msg.all = reader.u8();
  msg.item = reader.u16();
  msg.field = int16_t(reader.u16());
  if (reader.type() != MsgType::RefineryGoods || !reader.complete() || msg.op > 6 || msg.all > 1 || msg.field < -1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryStock& msg) {
  Writer writer(MsgType::RefineryStock);
  writer.u8(msg.refinery).u8(msg.request ? 1 : 0).i32(msg.total);
  for (int16_t regulator : msg.regulators) writer.u16(uint16_t(regulator));
  const size_t count = std::min<size_t>(msg.goods.size(), 255);
  writer.u8(uint8_t(count));
  for (size_t i = 0; i < count; ++i) writer.u16(uint16_t(msg.goods[i].first)).u16(uint16_t(msg.goods[i].second));
  writer.u8(msg.autoProduction);
  for (int32_t point : msg.points) writer.i32(point);
  putEntries(writer, msg.queue);
  putEntries(writer, msg.produced);
  return writer.data();
}
std::optional<RefineryStock> decodeRefineryStock(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryStock msg;
  msg.refinery = reader.u8();
  const uint8_t req = reader.u8();
  msg.request = req != 0;
  msg.total = reader.i32();
  for (int16_t& regulator : msg.regulators) regulator = int16_t(reader.u16());
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) {
    const int id = reader.u16(), units = reader.u16();
    msg.goods.push_back({id, units});
  }
  msg.autoProduction = reader.u8();
  for (int32_t& point : msg.points) point = reader.i32();
  msg.queue = getEntries(reader);
  msg.produced = getEntries(reader);
  if (reader.type() != MsgType::RefineryStock || !reader.complete() || req > 1 ||
      (msg.request && (count || !msg.queue.empty() || !msg.produced.empty())) || msg.total < 0 ||
      !regulatorsOk(msg.regulators) || msg.autoProduction > 1 || !entriesOk(msg.queue) || !entriesOk(msg.produced))
    return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const RefineryQueue& msg) {
  Writer writer(MsgType::RefineryQueue);
  writer.u8(msg.refinery);
  putEntries(writer, msg.orders);
  return writer.data();
}
std::optional<RefineryQueue> decodeRefineryQueue(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryQueue msg;
  msg.refinery = reader.u8();
  msg.orders = getEntries(reader);
  if (reader.type() != MsgType::RefineryQueue || !reader.complete() || !entriesOk(msg.orders)) return std::nullopt;
  return msg;
}
bool CameraEntry::operator==(const CameraEntry& other) const {
  return name == other.name && x == other.x && y == other.y && z == other.z && yaw == other.yaw &&
         pitch == other.pitch && time == other.time && std::equal(rows, rows + 9, other.rows);
}
std::vector<uint8_t> encode(const Camera& msg) {
  Writer writer(MsgType::Camera);
  writer.u8(msg.kind).u8(uint8_t(std::min<size_t>(msg.cameras.size(), 255)));
  for (size_t i = 0; i < msg.cameras.size() && i < 255; ++i) {
    const CameraEntry& camera = msg.cameras[i];
    writer.str(camera.name)
        .i32(camera.x)
        .i32(camera.y)
        .i32(camera.z)
        .u16(uint16_t(camera.yaw))
        .u16(uint16_t(camera.pitch));
    for (int16_t component : camera.rows) writer.u16(uint16_t(component));
    writer.i64(camera.time);
  }
  return writer.data();
}
std::optional<Camera> decodeCamera(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Camera msg;
  msg.kind = reader.u8();
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) {
    CameraEntry camera;
    camera.name = reader.str(30);  // FUN_004ae9f0: strncpy 0x1E
    camera.x = reader.i32();
    camera.y = reader.i32();
    camera.z = reader.i32();
    camera.yaw = int16_t(reader.u16());
    camera.pitch = int16_t(reader.u16());
    for (int16_t& component : camera.rows) component = int16_t(reader.u16());
    camera.time = reader.i64();
    msg.cameras.push_back(std::move(camera));
  }
  if (reader.type() != MsgType::Camera || !reader.complete() || msg.kind > 2 || (msg.kind < 2 && count != 1))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const UpgradeLicence& msg) {
  return Writer(MsgType::UpgradeLicence).u8(msg.bits).u8(msg.city).data();
}
std::optional<UpgradeLicence> decodeUpgradeLicence(const std::vector<uint8_t>& data) {
  Reader reader(data);
  UpgradeLicence msg;
  msg.bits = reader.u8();
  msg.city = reader.u8();
  if (reader.type() != MsgType::UpgradeLicence || !reader.complete() || msg.bits > 0x3F || msg.city > 6)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Purchase& msg) {
  return Writer(MsgType::Purchase)
      .u8(msg.kind)
      .u8(msg.city)
      .u16(uint16_t(msg.slot))
      .i32(msg.level)
      .i32(msg.x)
      .i32(msg.z)
      .data();
}
std::optional<Purchase> decodePurchase(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Purchase msg;
  msg.kind = reader.u8();
  msg.city = reader.u8();
  msg.slot = int16_t(reader.u16());
  msg.level = reader.i32();
  msg.x = reader.i32();
  msg.z = reader.i32();
  if (reader.type() != MsgType::Purchase || !reader.complete() || msg.kind < 1 || msg.kind > 5 || msg.city > 6)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TransportReport& msg) {
  Writer writer(MsgType::TransportReport);
  return writer.u8(toByte(msg.kind)).u16(msg.id).u8(msg.refinery).u8(msg.city).i32(msg.value).u32(msg.mine).data();
}
std::optional<TransportReport> decodeTransportReport(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TransportReport msg;
  msg.kind = TransportReportKind(reader.u8());
  msg.id = reader.u16();
  msg.refinery = reader.u8();
  msg.city = reader.u8();
  msg.value = reader.i32();
  msg.mine = reader.u32();
  if (reader.type() != MsgType::TransportReport || !reader.complete() ||
      toByte(msg.kind) > toByte(TransportReportKind::ListAll))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TransportInfo& msg) {
  Writer writer(MsgType::TransportInfo);
  writer.u8(toByte(msg.kind))
      .u16(msg.id)
      .u8(msg.refinery)
      .u8(msg.city)
      .u8(msg.flags)
      .u32(msg.ageMs)
      .str(msg.name.substr(0, 32));
  const size_t count = std::min<size_t>(msg.goods.size(), 255);
  writer.u8(uint8_t(count));
  for (size_t i = 0; i < count; ++i) writer.u16(uint16_t(msg.goods[i].first)).u16(uint16_t(msg.goods[i].second));
  return writer.data();
}
std::optional<TransportInfo> decodeTransportInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TransportInfo msg;
  msg.kind = TransportInfoKind(reader.u8());
  msg.id = reader.u16();
  msg.refinery = reader.u8();
  msg.city = reader.u8();
  msg.flags = reader.u8();
  msg.ageMs = reader.u32();
  msg.name = reader.str();
  const uint8_t count = reader.u8();
  for (int i = 0; i < count && !reader.fail(); ++i) {
    const int id = reader.u16(), units = reader.u16();
    msg.goods.push_back({id, units});
  }
  if (reader.type() != MsgType::TransportInfo || !reader.complete() ||
      toByte(msg.kind) > toByte(TransportInfoKind::DestroyedByReceiver) || msg.name.size() > 32 ||
      (count && msg.kind != TransportInfoKind::DestroyedByReceiver))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const MoneyTransfer& msg) {
  return Writer(MsgType::MoneyTransfer).u8(msg.result).i32(msg.amount).str(msg.name).data();
}
std::optional<MoneyTransfer> decodeMoneyTransfer(const std::vector<uint8_t>& data) {
  Reader reader(data);
  MoneyTransfer msg;
  msg.result = reader.u8();
  msg.amount = reader.i32();
  msg.name = reader.str(32);  // FUN_004ac6e0: strncpy 0x20
  if (reader.type() != MsgType::MoneyTransfer || !reader.complete() || msg.result > 2) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const RefineryRepair& msg) {
  return Writer(MsgType::RefineryRepair).u8(msg.refinery).u8(msg.place).u8(msg.kind).data();
}
std::optional<RefineryRepair> decodeRefineryRepair(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryRepair msg;
  msg.refinery = reader.u8();
  msg.place = reader.u8();
  msg.kind = reader.u8();
  if (reader.type() != MsgType::RefineryRepair || !reader.complete() || msg.kind > 2) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryAlarm& msg) { return Writer(MsgType::RefineryAlarm).u8(msg.refinery).data(); }
std::optional<RefineryAlarm> decodeRefineryAlarm(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryAlarm msg;
  msg.refinery = reader.u8();
  if (reader.type() != MsgType::RefineryAlarm || !reader.complete()) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const RefineryAccount& msg) {
  return Writer(MsgType::RefineryAccount).u8(msg.refinery).u8(msg.kind).i32(msg.amount).data();
}
std::optional<RefineryAccount> decodeRefineryAccount(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryAccount msg;
  msg.refinery = reader.u8();
  msg.kind = reader.u8();
  msg.amount = reader.i32();
  if (reader.type() != MsgType::RefineryAccount || !reader.complete() || msg.kind > 2 ||
      (msg.kind == 1 && msg.amount < 0))
    return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const WarFlags& msg) {
  Writer writer(MsgType::WarFlags);
  for (const auto& row : msg.war)
    for (uint8_t flag : row) writer.u8(flag);
  return writer.data();
}
std::optional<WarFlags> decodeWarFlags(const std::vector<uint8_t>& data) {
  Reader reader(data);
  WarFlags msg;
  for (auto& row : msg.war)
    for (uint8_t& flag : row) {
      flag = reader.u8();
      if (flag > 1) return std::nullopt;
    }
  if (reader.type() != MsgType::WarFlags || !reader.complete()) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const CityMission& msg) {
  return Writer(MsgType::CityMission).u8(msg.city).u8(msg.item).u8(msg.done).i32(msg.amount).i32(msg.price).data();
}
std::optional<CityMission> decodeCityMission(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityMission msg;
  msg.city = reader.u8();
  msg.item = reader.u8();
  msg.done = reader.u8();
  msg.amount = reader.i32();
  msg.price = reader.i32();
  if (reader.type() != MsgType::CityMission || !reader.complete() || msg.city < 1 || msg.city > 6 || msg.item == 0 ||
      msg.done > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const ScoreEvent& msg) {
  return Writer(MsgType::ScoreEvent).u8(msg.event).u8(msg.expel ? 1 : 0).u16(msg.index).data();
}
std::optional<ScoreEvent> decodeScoreEvent(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ScoreEvent msg;
  msg.event = reader.u8();
  const uint8_t ex = reader.u8();
  msg.index = reader.u16();
  msg.expel = ex == 1;
  // the original server: event > 0x1E -> "GetAction" + InvalidNetworkMessage
  if (reader.type() != MsgType::ScoreEvent || !reader.complete() || msg.event > 0x1E || ex > 1) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Score& msg) { return Writer(MsgType::Score).i32(msg.score).data(); }
std::optional<Score> decodeScore(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Score msg;
  msg.score = reader.i32();
  if (reader.type() != MsgType::Score || !reader.complete() || msg.score < 0) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const SalaryRequest& msg) { return Writer(MsgType::SalaryRequest).u32(msg.hours).data(); }
std::optional<SalaryRequest> decodeSalaryRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  SalaryRequest msg;
  msg.hours = reader.u32();
  if (reader.type() != MsgType::SalaryRequest || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Money& msg) {
  return Writer(MsgType::Money).u8(msg.source).u8(msg.kind).i32(msg.amount).i64(msg.time).str(msg.name).data();
}
std::optional<Money> decodeMoney(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Money msg;
  msg.source = reader.u8();
  msg.kind = reader.u8();
  msg.amount = reader.i32();
  msg.time = reader.i64();
  msg.name = reader.str(32);
  if (reader.type() != MsgType::Money || !reader.complete() || (msg.source != 0x25 && msg.source != 0xA5))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encodeCargoRequest() { return Writer(MsgType::CargoRequest).data(); }
std::vector<uint8_t> encode(const KeyAdd& msg) { return Writer(MsgType::KeyAdd).raw(msg.device).data(); }
std::optional<KeyAdd> decodeKeyAdd(const std::vector<uint8_t>& data) {
  Reader reader(data);
  KeyAdd msg;
  reader.raw(msg.device);
  if (reader.type() != MsgType::KeyAdd || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encodeScoresRequest() { return Writer(MsgType::ScoresRequest).data(); }
std::vector<uint8_t> encodeMissionsRequest() { return Writer(MsgType::MissionsRequest).data(); }

std::vector<uint8_t> encode(const TowerFire& msg) {
  return Writer(MsgType::TowerFire).u8(msg.refinery).u8(msg.place).u16(msg.target).u8(msg.upgrades).u8(msg.last).data();
}
std::optional<TowerFire> decodeTowerFire(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TowerFire msg;
  msg.refinery = reader.u8();
  msg.place = reader.u8();
  msg.target = reader.u16();
  msg.upgrades = reader.u8();
  msg.last = reader.u8();
  if (reader.type() != MsgType::TowerFire || !reader.complete() || msg.last > 1 || msg.upgrades > 0x3F)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TowerKill& msg) {
  return Writer(MsgType::TowerKill).u8(msg.refinery).u16(msg.victim).data();
}
std::optional<TowerKill> decodeTowerKill(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TowerKill msg;
  msg.refinery = reader.u8();
  msg.victim = reader.u16();
  if (reader.type() != MsgType::TowerKill || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceFire& msg) {
  Writer writer(MsgType::PoliceFire);
  writer.u8(msg.city).u8(msg.boat).u16(msg.target);
  for (int32_t coord : msg.pos) writer.i32(coord);
  for (int16_t component : msg.dir) writer.u16(static_cast<uint16_t>(component));
  return writer.data();
}
std::optional<PoliceFire> decodePoliceFire(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceFire msg;
  msg.city = reader.u8();
  msg.boat = reader.u8();
  msg.target = reader.u16();
  for (auto& coord : msg.pos) coord = reader.i32();
  for (auto& component : msg.dir) component = static_cast<int16_t>(reader.u16());
  if (reader.type() != MsgType::PoliceFire || !reader.complete() || msg.city < 1 || msg.city > 4 || msg.boat > 7)
    return std::nullopt;
  for (int16_t component : msg.dir)
    if (component < -1100 || component > 1100) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const EnvHit& msg) {
  return Writer(MsgType::EnvHit).u8(msg.source).u8(msg.ref).u8(toByte(msg.kind)).u8(msg.zone).u8(msg.amount).data();
}
std::optional<EnvHit> decodeEnvHit(const std::vector<uint8_t>& data) {
  Reader reader(data);
  EnvHit msg;
  msg.source = reader.u8();
  msg.ref = reader.u8();
  msg.kind = DamageKind(reader.u8());  // checked per source by the server
  msg.zone = reader.u8();
  msg.amount = reader.u8();
  if (reader.type() != MsgType::EnvHit || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryName& msg) {
  return Writer(MsgType::RefineryName).u8(msg.refinery).u8(msg.result).str(msg.name).data();
}
std::optional<RefineryName> decodeRefineryName(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryName msg;
  msg.refinery = reader.u8();
  msg.result = reader.u8();
  msg.name = reader.str(32);  // FUN_004ad480: strncpy 0x20
  if (reader.type() != MsgType::RefineryName || !reader.complete() || msg.result > 2) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const RefineryUpgradePrices& msg) {
  Writer writer(MsgType::RefineryUpgradePrices);
  writer.u8(msg.refinery);
  for (int32_t price : msg.prices) writer.i32(price);
  return writer.data();
}
std::optional<RefineryUpgradePrices> decodeRefineryUpgradePrices(const std::vector<uint8_t>& data) {
  Reader reader(data);
  RefineryUpgradePrices msg;
  msg.refinery = reader.u8();
  bool ok = true;
  for (int32_t& price : msg.prices) {
    price = reader.i32();
    ok = ok && price >= 0 && price <= kMaxUpgradePrice;
  }
  if (reader.type() != MsgType::RefineryUpgradePrices || !reader.complete() || !ok) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const ChatChannel& msg) {
  return Writer(MsgType::ChatChannel).u8(msg.slot).u16(msg.channel).data();
}
std::vector<uint8_t> encode(const ChatSay& msg) {
  return Writer(MsgType::ChatSay).u16(msg.channel).str(msg.text).data();
}
std::vector<uint8_t> encode(const ChatRelay& msg) {
  return Writer(MsgType::ChatRelay).u16(msg.channel).u16(msg.station).str(msg.name).str(msg.text).data();
}
std::optional<ChatChannel> decodeChatChannel(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatChannel msg;
  msg.slot = reader.u8();
  msg.channel = reader.u16();
  // GetNumber() <= 5
  if (reader.type() != MsgType::ChatChannel || !reader.complete() || msg.slot > 5)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const ChatFind& msg) { return Writer(MsgType::ChatFind).str(msg.name).data(); }
std::vector<uint8_t> encode(const ChatFound& msg) { return Writer(MsgType::ChatFound).u16(msg.station).data(); }
std::vector<uint8_t> encode(const ChatNotFound& msg) { return Writer(MsgType::ChatNotFound).u8(msg.busy).data(); }
std::vector<uint8_t> encode(const ChatPrivate& msg) {
  return Writer(MsgType::ChatPrivate).u16(msg.station).u8(msg.kind).u16(msg.room).str(msg.name).data();
}
std::vector<uint8_t> encode(const ChatMember& msg) {
  return Writer(MsgType::ChatMember).u16(msg.station).u8(msg.joined).str(msg.name).data();
}
std::optional<ChatPrivate> decodeChatPrivate(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatPrivate msg;
  msg.station = reader.u16();
  msg.kind = reader.u8();
  msg.room = reader.u16();
  msg.name = reader.str(kMaxNameLen);
  // byte 3 & 0x7F
  if (reader.type() != MsgType::ChatPrivate || !reader.complete() || msg.kind > 7)
    return std::nullopt;
  return msg;
}
std::optional<ChatMember> decodeChatMember(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatMember msg;
  msg.station = reader.u16();
  msg.joined = reader.u8();
  msg.name = reader.str(kMaxNameLen);
  if (reader.type() != MsgType::ChatMember || !reader.complete() || msg.joined > 1) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const ReportPlayer& msg) {
  Writer writer(MsgType::ReportPlayer);
  writer.u16(msg.station).str(msg.about).str(msg.subject).u16(uint16_t(msg.lines.size()));
  for (const std::string& line : msg.lines) writer.str(line);
  return writer.data();
}
std::optional<ReportPlayer> decodeReportPlayer(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ReportPlayer msg;
  msg.station = reader.u16();
  msg.about = reader.str(kMaxNameLen);
  msg.subject = reader.str(64);  // EDIT 53 / 0x93 strncpy 0x40
  const uint16_t count = reader.u16();
  if (count > 400) return std::nullopt;  // PlayerReport::kMaxLines
  // PlayerReport::kMaxLine
  for (uint16_t i = 0; i < count && !reader.fail(); ++i)
    msg.lines.push_back(reader.str(300));
  if (reader.type() != MsgType::ReportPlayer || !reader.complete()) return std::nullopt;
  return msg;
}
std::optional<ChatFind> decodeChatFind(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatFind msg;
  msg.name = reader.str(kMaxNameLen);  // FUN_004ae0c0: strncpy 0x20
  if (reader.type() != MsgType::ChatFind || !reader.complete() || msg.name.empty()) return std::nullopt;
  return msg;
}
std::optional<ChatFound> decodeChatFound(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatFound msg;
  msg.station = reader.u16();
  if (reader.type() != MsgType::ChatFound || !reader.complete() || msg.station == 0) return std::nullopt;
  return msg;
}
std::optional<ChatNotFound> decodeChatNotFound(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatNotFound msg;
  msg.busy = reader.u8();
  if (reader.type() != MsgType::ChatNotFound || !reader.complete() || msg.busy > 1) return std::nullopt;
  return msg;
}
std::optional<ChatSay> decodeChatSay(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatSay msg;
  msg.channel = reader.u16();
  msg.text = reader.str(255);  // FUN_0041cef0: at most 255 characters
  if (reader.type() != MsgType::ChatSay || !reader.complete() || msg.text.empty()) return std::nullopt;
  return msg;
}
std::optional<ChatRelay> decodeChatRelay(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ChatRelay msg;
  msg.channel = reader.u16();
  msg.station = reader.u16();
  msg.name = reader.str(32);
  msg.text = reader.str(255);
  if (reader.type() != MsgType::ChatRelay || !reader.complete() || msg.text.empty()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const ScoreList& msg) {
  Writer writer(MsgType::ScoreList);
  const size_t count = std::min<size_t>(msg.entries.size(), 10);
  writer.u8(uint8_t(count));
  for (size_t i = 0; i < count; ++i) {
    const ScoreEntry& entry = msg.entries[i];
    writer.str(entry.name).u8(entry.rank).u16(entry.kills).u16(entry.downed).u16(entry.crashes).i32(entry.points);
  }
  return writer.data();
}
std::optional<ScoreList> decodeScoreList(const std::vector<uint8_t>& data) {
  Reader reader(data);
  ScoreList msg;
  const int count = reader.u8();
  if (count > 10) return std::nullopt;
  for (int i = 0; i < count; ++i) {
    ScoreEntry entry;
    entry.name = reader.str(32);  // the original server: strncpy of 0x20
    entry.rank = reader.u8();
    entry.kills = reader.u16();
    entry.downed = reader.u16();
    entry.crashes = reader.u16();
    entry.points = reader.i32();
    msg.entries.push_back(std::move(entry));
  }
  if (reader.type() != MsgType::ScoreList || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Pickup& msg) {
  return Writer(MsgType::Pickup).i64(msg.key).u16(uint16_t(msg.item)).data();
}
std::optional<Pickup> decodePickup(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Pickup msg;
  msg.key = reader.i64();
  msg.item = int16_t(reader.u16());
  if (reader.type() != MsgType::Pickup || !reader.complete() || (msg.key < 0 && msg.item < 0)) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CityInfo& msg) {
  Writer writer(MsgType::CityInfo);
  for (int c = 1; c <= 4; ++c) writer.i32(msg.online[c]).i32(msg.members[c]);
  return writer.data();
}
std::optional<CityInfo> decodeCityInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CityInfo msg;
  for (int c = 1; c <= 4; ++c) {
    msg.online[c] = reader.i32();
    msg.members[c] = reader.i32();
    if (msg.online[c] < 0 || msg.members[c] < 0) return std::nullopt;
  }
  if (reader.type() != MsgType::CityInfo || !reader.complete()) return std::nullopt;
  return msg;
}
int startCapital(const int32_t members[5], int city) {
  int richerCities = 0;
  if (city >= 1 && city <= 4)
    for (int c = 1; c <= 4; ++c) richerCities += members[city] < members[c];
  return (richerCities * 5 + 20) * 1000;
}
std::vector<uint8_t> encode(const MineList& msg) {
  Writer writer(MsgType::Mines);
  const size_t count = std::min(msg.mines.size(), kMaxMineInfos);
  writer.u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i) {
    const MineInfo& mine = msg.mines[i];
    writer.u32(mine.id).u16(mine.owner).u8(mine.kind).i32(mine.pos[0]).i32(mine.pos[1]).i32(mine.pos[2]).u8(mine.flags);
  }
  return writer.data();
}
std::optional<MineList> decodeMineList(const std::vector<uint8_t>& data) {
  Reader reader(data);
  MineList msg;
  const size_t count = reader.u8();
  if (count > kMaxMineInfos) return std::nullopt;
  for (size_t i = 0; i < count && !reader.fail(); ++i) {
    MineInfo mine;
    mine.id = reader.u32();
    mine.owner = reader.u16();
    mine.kind = reader.u8();
    for (auto& coord : mine.pos) coord = reader.i32();
    mine.flags = reader.u8();
    if (mine.kind > 2) return std::nullopt;
    msg.mines.push_back(mine);
  }
  if (reader.type() != MsgType::Mines || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const MineGone& msg) {
  return Writer(MsgType::MineGone)
      .u32(msg.id)
      .i32(msg.pos[0])
      .i32(msg.pos[1])
      .i32(msg.pos[2])
      .u8(msg.exploded ? 1 : 0)
      .data();
}
std::optional<MineGone> decodeMineGone(const std::vector<uint8_t>& data) {
  Reader reader(data);
  MineGone msg;
  msg.id = reader.u32();
  for (auto& coord : msg.pos) coord = reader.i32();
  const uint8_t explodedByte = reader.u8();
  msg.exploded = explodedByte != 0;
  if (reader.type() != MsgType::MineGone || !reader.complete() || explodedByte > 1) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const PlayerInfo& msg) {
  return Writer(MsgType::PlayerInfo)
      .u16(msg.station)
      .u8(msg.city)
      .u8(msg.cityFlags)
      .u8(msg.beaconFlags)
      .str(msg.name)
      .u8(msg.rank)
      .data();
}
std::optional<PlayerInfo> decodePlayerInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PlayerInfo msg;
  msg.station = reader.u16();
  msg.city = reader.u8();
  msg.cityFlags = reader.u8();
  msg.beaconFlags = reader.u8();
  msg.name = reader.str(kMaxNameLen);
  msg.rank = reader.u8();
  if (reader.type() != MsgType::PlayerInfo || !reader.complete()) return std::nullopt;
  return msg;
}

std::vector<uint8_t> encode(const Hits& msg, bool taken) {
  Writer writer(taken ? MsgType::HitsTaken : MsgType::Hits);
  const size_t count = std::min(msg.entries.size(), kMaxHitEntries);
  writer.u16(msg.station).u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i) {
    const HitEntry& hit = msg.entries[i];
    writer.u8(toByte(hit.kind)).u8(hit.origin).u8(hit.value).u8(hit.amount);
  }
  if (taken) writer.u32(msg.seq);
  return writer.data();
}
std::optional<Hits> decodeHits(const std::vector<uint8_t>& data, bool taken) {
  Reader reader(data);
  Hits msg;
  msg.station = reader.u16();
  const size_t count = reader.u8();
  if (count == 0 || count > kMaxHitEntries) return std::nullopt;
  for (size_t i = 0; i < count && !reader.fail(); ++i) {
    HitEntry hit;
    hit.kind = DamageKind(reader.u8());  // any kind: the receiver's damage function decides
    hit.origin = reader.u8();
    hit.value = reader.u8();
    hit.amount = reader.u8();
    // original: 3 bits of origin (0/0x40/0x80/0x20), 5 of value
    if (hit.origin > 3 || hit.value > 31)
      return std::nullopt;
    msg.entries.push_back(hit);
  }
  if (taken) msg.seq = reader.u32();
  if (reader.type() != (taken ? MsgType::HitsTaken : MsgType::Hits) || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Destroyed& msg) {
  return Writer(MsgType::Destroyed).u16(msg.shooter).u8(msg.cause).u8(msg.city).data();
}
std::optional<Destroyed> decodeDestroyed(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Destroyed msg;
  msg.shooter = reader.u16();
  msg.cause = reader.u8();
  msg.city = reader.u8();
  // original: cause bits 0..4 <= 21, city bits 5..7 <= 6, else invalid message
  if (reader.type() != MsgType::Destroyed || !reader.complete() || msg.cause > CauseMax || msg.city > 6)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const KillNotice& msg) {
  return Writer(MsgType::KillNotice)
      .u8(msg.cause)
      .u16(msg.victim)
      .u16(msg.shooter)
      .u8(msg.city)
      .str(msg.victimName)
      .str(msg.shooterName)
      .data();
}
std::optional<KillNotice> decodeKillNotice(const std::vector<uint8_t>& data) {
  Reader reader(data);
  KillNotice msg;
  msg.cause = reader.u8();
  msg.victim = reader.u16();
  msg.shooter = reader.u16();
  msg.city = reader.u8();
  msg.victimName = reader.str(kMaxNameLen);
  msg.shooterName = reader.str(kMaxNameLen);
  if (reader.type() != MsgType::KillNotice || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TeamScores& msg) {
  Writer writer(MsgType::TeamScores);
  for (const TeamScore& team : msg.team) writer.i32(team.losses).i32(team.kills).i32(team.crashes).i32(team.members);
  return writer.data();
}
std::optional<TeamScores> decodeTeamScores(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TeamScores msg;
  for (TeamScore& team : msg.team) {
    team.losses = reader.i32();
    team.kills = reader.i32();
    team.crashes = reader.i32();
    team.members = reader.i32();
  }
  if (reader.type() != MsgType::TeamScores || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const GameInfo& msg) {
  return Writer(MsgType::GameInfo)
      .u8(msg.gameMode)
      .u8(msg.arena)
      .i32(msg.x0)
      .i32(msg.z0)
      .i32(msg.dx)
      .i32(msg.dz)
      .data();
}
std::optional<GameInfo> decodeGameInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  GameInfo msg;
  msg.gameMode = reader.u8();
  msg.arena = reader.u8();
  msg.x0 = reader.i32();
  msg.z0 = reader.i32();
  msg.dx = reader.i32();
  msg.dz = reader.i32();
  if (reader.type() != MsgType::GameInfo || !reader.complete()) return std::nullopt;
  return msg;
}

bool validPlayerName(const std::string& name) {
  if (name.empty() || name.size() > kMaxNameLen) return false;
  if (name.front() == ' ' || name.back() == ' ') return false;
  for (unsigned char ch : name)
    if (ch < 0x20 || ch == 0x7F) return false;
  return true;
}

// ---- outposts ----
std::vector<uint8_t> encode(const OutpostInfo& msg) {
  Writer writer(MsgType::OutpostInfo);
  writer.u8(msg.outpost).u8(msg.request ? 1 : 0);
  if (msg.request) return writer.data();
  writer.u8(msg.owner).u8(msg.home).u8(uint8_t(msg.platforms.size()));
  for (const OutpostPlatformInfo& platform : msg.platforms)
    writer.u8(platform.box).u8(platform.damage).u8(platform.playerCity).u8(platform.rank).str(platform.name);
  return writer.data();
}
std::optional<OutpostInfo> decodeOutpostInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostInfo msg;
  msg.outpost = reader.u8();
  const uint8_t req = reader.u8();
  msg.request = req == 1;
  bool ok = req <= 1 && msg.outpost < 12;  // GetNumber() <= 0xB
  if (!msg.request) {
    msg.owner = reader.u8();
    msg.home = reader.u8();
    const uint8_t count = reader.u8();
    ok = ok && count <= kOutpostPlatforms && msg.owner <= 6 && msg.home <= 6;
    for (int i = 0; ok && i < count; ++i) {
      OutpostPlatformInfo platform;
      platform.box = reader.u8();
      platform.damage = reader.u8();
      platform.playerCity = reader.u8();
      platform.rank = reader.u8();
      platform.name = reader.str(32);
      ok = platform.box <= 6 && platform.playerCity <= 6;
      msg.platforms.push_back(platform);
    }
  }
  if (reader.type() != MsgType::OutpostInfo || !reader.complete() || !ok) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const OutpostBox& msg) {
  Writer writer(MsgType::OutpostBox);
  writer.u8(msg.outpost)
      .u8(msg.platform)
      .u8(msg.city)
      .u8(msg.stage)
      .u8(msg.refused ? 1 : 0)
      .u8(msg.damage)
      .u16(msg.station);
  for (int32_t coord : msg.pos) writer.i32(coord);
  for (int16_t component : msg.dir) writer.u16(uint16_t(component));
  writer.u8(msg.playerCity).u8(msg.rank).str(msg.name);
  return writer.data();
}
std::optional<OutpostBox> decodeOutpostBox(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostBox msg;
  msg.outpost = reader.u8();
  msg.platform = reader.u8();
  msg.city = reader.u8();
  msg.stage = reader.u8();
  const uint8_t refused = reader.u8();
  msg.refused = refused == 1;
  msg.damage = reader.u8();
  msg.station = reader.u16();
  for (int32_t& coord : msg.pos) coord = reader.i32();
  for (int16_t& component : msg.dir) component = int16_t(reader.u16());
  msg.playerCity = reader.u8();
  msg.rank = reader.u8();
  msg.name = reader.str(32);
  // the original server: GetNumber <= 0xB, GetCity <= 6, GetPlatformNumber <= 7
  if (reader.type() != MsgType::OutpostBox || !reader.complete() || msg.outpost > 11 || msg.platform > 7 ||
      msg.city < 1 || msg.city > 6 || msg.stage > 1 || refused > 1 || msg.playerCity > 6)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const OutpostDamage& msg) {
  return Writer(MsgType::OutpostDamage)
      .u8(msg.outpost)
      .u8(msg.platform)
      .u8(msg.damage)
      .u8(msg.destroyed ? 1 : 0)
      .u16(msg.shooter)
      .data();
}
std::optional<OutpostDamage> decodeOutpostDamage(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostDamage msg;
  msg.outpost = reader.u8();
  msg.platform = reader.u8();
  msg.damage = reader.u8();
  const uint8_t destroyed = reader.u8();
  msg.destroyed = destroyed == 1;
  msg.shooter = reader.u16();
  if (reader.type() != MsgType::OutpostDamage || !reader.complete() || msg.outpost > 11 || msg.platform > 7 ||
      destroyed > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const OutpostMission& msg) {
  return Writer(MsgType::OutpostMission).u8(msg.outpost).u8(msg.city).u8(msg.start ? 1 : 0).data();
}
std::optional<OutpostMission> decodeOutpostMission(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostMission msg;
  msg.outpost = reader.u8();
  msg.city = reader.u8();
  const uint8_t start = reader.u8();
  msg.start = start == 1;
  if (reader.type() != MsgType::OutpostMission || !reader.complete() || msg.outpost > 11 || msg.city < 1 ||
      msg.city > 4 || start > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceRequest& msg) {
  return Writer(MsgType::PoliceRequest).u8(msg.city).u8(msg.mask).data();
}
std::optional<PoliceRequest> decodePoliceRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceRequest msg;
  msg.city = reader.u8();
  msg.mask = reader.u8();
  if (reader.type() != MsgType::PoliceRequest || !reader.complete() || msg.city < 1 || msg.city > 4 || msg.mask == 0)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceBoatState& msg) {
  Writer writer(MsgType::PoliceBoatState);
  writer.u8(msg.kind).u8(msg.city).u8(msg.boat).u8(msg.state).u16(msg.target);
  for (int32_t coord : msg.pos) writer.i32(coord);
  for (int16_t component : msg.dir) writer.u16(static_cast<uint16_t>(component));
  writer.i64(msg.time);
  return writer.data();
}
std::optional<PoliceBoatState> decodePoliceBoatState(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceBoatState msg;
  msg.kind = reader.u8();
  msg.city = reader.u8();
  msg.boat = reader.u8();
  msg.state = reader.u8();
  msg.target = reader.u16();
  for (auto& coord : msg.pos) coord = reader.i32();
  for (auto& component : msg.dir) component = static_cast<int16_t>(reader.u16());
  msg.time = reader.i64();
  if (reader.type() != MsgType::PoliceBoatState || !reader.complete() || msg.kind > 2 || msg.city < 1 || msg.city > 4 ||
      msg.boat > 7 || msg.state > 4)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceLeave& msg) {
  return Writer(MsgType::PoliceLeave).u8(msg.city).u8(msg.boat).data();
}
std::optional<PoliceLeave> decodePoliceLeave(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceLeave msg;
  msg.city = reader.u8();
  msg.boat = reader.u8();
  if (reader.type() != MsgType::PoliceLeave || !reader.complete() || msg.city < 1 || msg.city > 4 || msg.boat > 7)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceDamage& msg) {
  return Writer(MsgType::PoliceDamage)
      .u8(msg.city)
      .u8(msg.boat)
      .u8(msg.damage)
      .u8(msg.mine ? 1 : 0)
      .u8(msg.band)
      .u32(msg.mineId)
      .data();
}
std::optional<PoliceDamage> decodePoliceDamage(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceDamage msg;
  msg.city = reader.u8();
  msg.boat = reader.u8();
  msg.damage = reader.u8();
  const uint8_t mine = reader.u8();
  msg.mine = mine == 1;
  msg.band = reader.u8();
  msg.mineId = reader.u32();
  if (reader.type() != MsgType::PoliceDamage || !reader.complete() || msg.city < 1 || msg.city > 4 || msg.boat > 7 ||
      mine > 1 || msg.band > 2 || (!msg.mine && msg.damage > 0x82))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const PoliceDestroyed& msg) {
  return Writer(MsgType::PoliceDestroyed)
      .u8(msg.city)
      .u8(msg.boat)
      .u8(msg.mine ? 1 : 0)
      .u16(msg.shooter)
      .i64(msg.time)
      .data();
}
std::optional<PoliceDestroyed> decodePoliceDestroyed(const std::vector<uint8_t>& data) {
  Reader reader(data);
  PoliceDestroyed msg;
  msg.city = reader.u8();
  msg.boat = reader.u8();
  const uint8_t mine = reader.u8();
  msg.mine = mine == 1;
  msg.shooter = reader.u16();
  msg.time = reader.i64();
  if (reader.type() != MsgType::PoliceDestroyed || !reader.complete() || msg.city < 1 || msg.city > 4 || msg.boat > 7 ||
      mine > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const OutpostAlarm& msg) { return Writer(MsgType::OutpostAlarm).u8(msg.outpost).data(); }
std::optional<OutpostAlarm> decodeOutpostAlarm(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostAlarm msg;
  msg.outpost = reader.u8();
  if (reader.type() != MsgType::OutpostAlarm || !reader.complete() || msg.outpost > 11) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const OutpostPlayer& msg) {
  return Writer(MsgType::OutpostPlayer).u8(msg.outpost).u8(msg.platform).u8(msg.city).u8(msg.rank).data();
}
std::optional<OutpostPlayer> decodeOutpostPlayer(const std::vector<uint8_t>& data) {
  Reader reader(data);
  OutpostPlayer msg;
  msg.outpost = reader.u8();
  msg.platform = reader.u8();
  msg.city = reader.u8();
  msg.rank = reader.u8();
  if (reader.type() != MsgType::OutpostPlayer || !reader.complete() || msg.outpost > 11 || msg.platform > 7 ||
      msg.city > 6)
    return std::nullopt;
  return msg;
}

}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const AnimalAttack& msg) {
  Writer writer(MsgType::AnimalAttack);
  writer.u8(toByte(msg.kind)).u16(msg.animal).u16(msg.station).i64(msg.time);
  for (int k = 0; k < 3; ++k) writer.i32(msg.pos[k]);
  for (int k = 0; k < 3; ++k) writer.u16(static_cast<uint16_t>(msg.dir[k]));
  return writer.u8(msg.reason).data();
}
std::optional<AnimalAttack> decodeAnimalAttack(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AnimalAttack msg;
  msg.kind = AnimalAttackKind(reader.u8());
  msg.animal = reader.u16();
  msg.station = reader.u16();
  msg.time = reader.i64();
  for (int k = 0; k < 3; ++k) msg.pos[k] = reader.i32();
  for (int k = 0; k < 3; ++k) msg.dir[k] = static_cast<int16_t>(reader.u16());
  msg.reason = reader.u8();
  if (reader.type() != MsgType::AnimalAttack || !reader.complete() ||
      toByte(msg.kind) > toByte(AnimalAttackKind::ChaseStarted) || msg.reason > 1)
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const AnimalKilled& msg) {
  Writer writer(MsgType::AnimalKilled);
  writer.u16(msg.animal).u16(msg.station).i64(msg.time);
  for (int k = 0; k < 3; ++k) writer.i32(msg.pos[k]);
  for (int k = 0; k < 3; ++k) writer.u16(static_cast<uint16_t>(msg.dir[k]));
  for (int k = 0; k < 3; ++k) writer.u16(static_cast<uint16_t>(msg.up[k]));
  return writer.u8(msg.shredded ? 1 : 0).data();
}
std::optional<AnimalKilled> decodeAnimalKilled(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AnimalKilled msg;
  msg.animal = reader.u16();
  msg.station = reader.u16();
  msg.time = reader.i64();
  for (int k = 0; k < 3; ++k) msg.pos[k] = reader.i32();
  for (int k = 0; k < 3; ++k) msg.dir[k] = static_cast<int16_t>(reader.u16());
  for (int k = 0; k < 3; ++k) msg.up[k] = static_cast<int16_t>(reader.u16());
  const uint8_t sh = reader.u8();
  msg.shredded = sh == 1;
  if (reader.type() != MsgType::AnimalKilled || !reader.complete() || sh > 1) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const AnimalEvent& msg) {
  return Writer(MsgType::AnimalEvent)
      .u8(toByte(msg.kind))
      .u16(msg.animal)
      .u16(msg.station)
      .u16(msg.value)
      .i64(msg.time)
      .data();
}
std::optional<AnimalEvent> decodeAnimalEvent(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AnimalEvent msg;
  msg.kind = AnimalEventKind(reader.u8());
  msg.animal = reader.u16();
  msg.station = reader.u16();
  msg.value = reader.u16();
  msg.time = reader.i64();
  if (reader.type() != MsgType::AnimalEvent || !reader.complete() || toByte(msg.kind) > toByte(AnimalEventKind::Flee))
    return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const AnimalSquare& msg) { return Writer(MsgType::AnimalSquare).u16(msg.first).data(); }
std::optional<AnimalSquare> decodeAnimalSquare(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AnimalSquare msg;
  msg.first = reader.u16();
  if (reader.type() != MsgType::AnimalSquare || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const AnimalSquareInfo& msg) {
  Writer writer(MsgType::AnimalSquareInfo);
  writer.u16(msg.first).i64(msg.time);
  for (uint16_t age : msg.ages) writer.u16(age);
  return writer.data();
}
std::optional<AnimalSquareInfo> decodeAnimalSquareInfo(const std::vector<uint8_t>& data) {
  Reader reader(data);
  AnimalSquareInfo msg;
  msg.first = reader.u16();
  msg.time = reader.i64();
  for (uint16_t& age : msg.ages) age = reader.u16();
  if (reader.type() != MsgType::AnimalSquareInfo || !reader.complete()) return std::nullopt;
  return msg;
}
}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const TerrainCellsRequest& msg) {
  return Writer(MsgType::TerrainCellsRequest).i32(msg.pos[0]).i32(msg.pos[1]).i32(msg.pos[2]).data();
}
std::optional<TerrainCellsRequest> decodeTerrainCellsRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TerrainCellsRequest msg;
  for (int32_t& coord : msg.pos) coord = reader.i32();
  if (reader.type() != MsgType::TerrainCellsRequest || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const TerrainCells& msg) {
  Writer writer(MsgType::TerrainCells);
  const size_t count = std::min(msg.keys.size(), kMaxTerrainKeys);
  writer.u8(msg.area ? 1 : 0).i32(msg.cx).i32(msg.cz).u8(msg.radius).u16(static_cast<uint16_t>(count));
  for (size_t i = 0; i < count; ++i) writer.i64(msg.keys[i]);
  return writer.data();
}
std::optional<TerrainCells> decodeTerrainCells(const std::vector<uint8_t>& data) {
  Reader reader(data);
  TerrainCells msg;
  const uint8_t area = reader.u8();
  msg.area = area == 1;
  msg.cx = reader.i32();
  msg.cz = reader.i32();
  msg.radius = reader.u8();
  const uint16_t count = reader.u16();
  if (count > kMaxTerrainKeys || area > 1) return std::nullopt;
  for (uint16_t i = 0; i < count; ++i) msg.keys.push_back(reader.i64());
  if (reader.type() != MsgType::TerrainCells || !reader.complete()) return std::nullopt;
  for (int64_t key : msg.keys)
    if (key < 0) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const WeaponEffect& msg) {
  return Writer(MsgType::WeaponEffect).u8(msg.kind).u16(msg.station).u16(msg.value).data();
}
std::optional<WeaponEffect> decodeWeaponEffect(const std::vector<uint8_t>& data) {
  Reader reader(data);
  WeaponEffect msg;
  msg.kind = reader.u8();
  msg.station = reader.u16();
  msg.value = reader.u16();
  if (reader.type() != MsgType::WeaponEffect || !reader.complete() || msg.kind > 2) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const DockFlight& msg) {
  return Writer(MsgType::DockFlight).u16(msg.station).u16(msg.inst).u8(msg.gate).data();
}
std::optional<DockFlight> decodeDockFlight(const std::vector<uint8_t>& data) {
  Reader reader(data);
  DockFlight msg;
  msg.station = reader.u16();
  msg.inst = reader.u16();
  msg.gate = reader.u8();
  if (reader.type() != MsgType::DockFlight || !reader.complete()) return std::nullopt;
  return msg;
}
}  // namespace sarac::net

namespace sarac::net {
std::vector<uint8_t> encode(const CitySaracsRequest& msg) {
  return Writer(MsgType::CitySaracsRequest).u8(msg.city).data();
}
std::optional<CitySaracsRequest> decodeCitySaracsRequest(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CitySaracsRequest msg;
  msg.city = reader.u8();
  if (reader.type() != MsgType::CitySaracsRequest || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const CitySaracs& msg) {
  Writer writer(MsgType::CitySaracs);
  const size_t count = std::min(msg.pos.size(), kMaxCitySaracs);
  writer.u8(msg.city).u8(msg.last ? 1 : 0).u16(msg.total).u16(msg.inst).u8(msg.gate).u8(static_cast<uint8_t>(count));
  for (size_t i = 0; i < count; ++i) writer.i32(msg.pos[i][0]).i32(msg.pos[i][1]).i32(msg.pos[i][2]);
  return writer.data();
}
std::optional<CitySaracs> decodeCitySaracs(const std::vector<uint8_t>& data) {
  Reader reader(data);
  CitySaracs msg;
  msg.city = reader.u8();
  const uint8_t last = reader.u8();
  msg.last = last == 1;
  msg.total = reader.u16();
  msg.inst = reader.u16();
  msg.gate = reader.u8();
  const uint8_t count = reader.u8();
  if (count > kMaxCitySaracs || last > 1) return std::nullopt;
  for (uint8_t i = 0; i < count; ++i) msg.pos.push_back({reader.i32(), reader.i32(), reader.i32()});
  if (reader.type() != MsgType::CitySaracs || !reader.complete()) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encodeStartInfoDone() { return Writer(MsgType::StartInfoDone).data(); }
std::vector<uint8_t> encode(const LauncherShot& msg) {
  Writer writer(MsgType::LauncherShot);
  writer.u16(msg.station).u16(msg.target).u8(toByte(msg.type)).u8(msg.id).u8(msg.stealth ? 1 : 0);
  for (int k = 0; k < 3; ++k) writer.i32(msg.pos[size_t(k)]);
  for (int k = 0; k < 3; ++k) writer.u16(static_cast<uint16_t>(msg.dir[size_t(k)]));
  return writer.data();
}
std::optional<LauncherShot> decodeLauncherShot(const std::vector<uint8_t>& data) {
  Reader reader(data);
  LauncherShot msg;
  msg.station = reader.u16();
  msg.target = reader.u16();
  msg.type = WeaponType(reader.u8());
  msg.id = reader.u8();
  const uint8_t st = reader.u8();
  msg.stealth = st == 1;
  for (int k = 0; k < 3; ++k) msg.pos[size_t(k)] = reader.i32();
  for (int k = 0; k < 3; ++k) msg.dir[size_t(k)] = static_cast<int16_t>(reader.u16());
  if (reader.type() != MsgType::LauncherShot || !reader.complete() || st > 1) return std::nullopt;
  return msg;
}
std::vector<uint8_t> encode(const Deposit& msg) {
  Writer writer(MsgType::Deposit);
  writer.u8(msg.kind).u32(msg.id).u16(msg.item);
  for (int k = 0; k < 3; ++k) writer.i32(msg.pos[size_t(k)]);
  writer.i32(msg.points).u16(msg.home);
  return writer.data();
}
std::optional<Deposit> decodeDeposit(const std::vector<uint8_t>& data) {
  Reader reader(data);
  Deposit msg;
  msg.kind = reader.u8();
  msg.id = reader.u32();
  msg.item = reader.u16();
  for (int k = 0; k < 3; ++k) msg.pos[size_t(k)] = reader.i32();
  msg.points = reader.i32();
  msg.home = reader.u16();
  if (reader.type() != MsgType::Deposit || !reader.complete() || msg.kind > 1 || msg.points < 0) return std::nullopt;
  return msg;
}
}  // namespace sarac::net
