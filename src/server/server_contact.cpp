// The server: docking, towing, cities, radio, private chat and the trade room.
#include "opensarac_version.h"
#include "game/animal_chase.h"
#include "game/ram_sim.h"
#include "server/server.h"

#include "game/move_rules.h"
#include "game/police.h"
#include "game/weapons.h"

#include "game/cargo.h"
#include "game/radio.h"
#include "game/drydock.h"
#include "game/refinery_ui.h"
#include "game/teleport.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <cmath>

#include "net/game_bridge.h"
#include "net/protocol.h"
#include "server/ram_check.h"
#include "server/db/schema.h"
#include "server/economy_store.h"
#include "server/mine_store.h"
#include "server/refinery_store.h"
#include "server/visibility.h"

#include "server/server_internal.h"

namespace sarac::server {

using namespace sarac::net;

void Server::reject(Session& session, int reason, const std::string& text) {
  t_.send(session.conn, encode(Reject{static_cast<RejectReason>(reason), text}), Delivery::Reliable);
  session.closing = true;
  dropQueue_.push_back(session.conn);
}

Server::Session* Server::sessionOf(uint16_t st) {
  const Session* found = station(st);
  return found ? &sessions_.at(found->conn) : nullptr;
}

void Server::undockPair(Session& session) {
  // A243
  std::erase_if(trades_, [&](const PendingTrade& trade) {
    return trade.from == session.station || trade.to == session.station;
  });
  if (const uint16_t id = tradeRoomOf(session.station)) closeTradeRoom(id, 0);  // A242
  if (Session* partner = sessionOf(session.dockedWith)) {
    if (partner->dockedWith == session.station) {
      t_.send(partner->conn, encode(DockRelease{session.station}), Delivery::Reliable);
      partner->dockedWith = 0;
    }
  }
  t_.send(session.conn, encode(DockRelease{session.dockedWith}), Delivery::Reliable);
  session.dockedWith = 0;
}

// Original 0x1C (FUN_004ac420 from Player_DockToPlayer): relayed to the asked station. Own (A220): only with
// both docking devices out, no capsule, contact and the nose-to-nose pose the server computes from the asker's report;
// neither may be docked to somebody else.
void Server::onDockRequest(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeDockRequest(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed dock request");
  Session* target = sessionOf(msg->station);
  const ShipInfo* ai = sender.hasState ? mines_.ship(sender.state.shipType) : nullptr;
  const ShipInfo* bi = target && target->hasState ? mines_.ship(target->state.shipType) : nullptr;
  if (!target || target == &sender || !ai || !bi || sender.dockedWith ||
      (target->dockedWith && target->dockedWith != sender.station) ||
      !dockPlausible(sender.state, *ai, target->state, *bi, *msg, cfg_.dockContactSlackCm, cfg_.dockPosSlackCm)) {
    ++refusedDocks_;
    return;
  }
  sender.dockAsked = target->station;
  sender.dockAskedMs = nowMs;
  std::copy(std::begin(msg->pos), std::end(msg->pos), sender.dockAskedPos);
  DockRequest out = *msg;
  out.station = sender.station;
  t_.send(target->conn, encode(out), Delivery::Reliable);
}

// Original 0x1D (FUN_004ac480): only as the answer to a request of that station younger than 5000 ms (its wait 3000 ms
// plus the way there and back, A220) or within the docked pair; the pair is docked from now on
void Server::onDockAccept(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeDockAccept(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed dock accept");
  Session* asker = sessionOf(msg->station);
  const bool asked = asker && asker->dockAsked == sender.station && nowMs - asker->dockAskedMs <= 5000;
  const bool pair = asker && asker->dockedWith == sender.station && sender.dockedWith == asker->station;
  if (!asked && !pair) {
    ++refusedDocks_;
    return;
  }
  if (asked) {
    asker->dockAsked = 0;
    asker->dockedWith = sender.station;
    sender.dockedWith = asker->station;
    std::copy(std::begin(asker->state.pos), std::end(asker->state.pos), asker->dockPos);
    std::copy(std::begin(asker->dockAskedPos), std::end(asker->dockAskedPos), sender.dockPos);
  }
  t_.send(asker->conn, encode(DockAccept{sender.station}), Delivery::Reliable);
}

// Original 0xB8 (FUN_004ae570 from FUN_004c06e0): only within the docked pair
void Server::onDockRelease(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeDockRelease(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed dock release");
  Session* partner = sessionOf(msg->station);
  if (!partner || sender.dockedWith != partner->station || partner->dockedWith != sender.station) {
    ++refusedDocks_;
    return;
  }
  sender.dockedWith = 0;
  partner->dockedWith = 0;
  // A243
  std::erase_if(trades_, [&](const PendingTrade& trade) {
    return trade.from == sender.station || trade.to == sender.station;
  });
  if (const uint16_t id = tradeRoomOf(sender.station)) closeTradeRoom(id, 0);  // A242
  t_.send(partner->conn, encode(DockRelease{sender.station}), Delivery::Reliable);
}

// A223: the winch tow. Original 0xA7 / 0xA8 / 0xA9 relayed to one, 0x2D to all, unchecked;
// OpenSARAC checks the client's rules on the last accepted reports (server/ram_check.h) and keeps the pairs: a request
// only from a tower ready (FUN_004c3190) to a towable SARAC (FUN_00528cb0) within the kingpin's reach, neither docked,
// towing nor towed, 4000 ms after the tower's last release; a refused request is answered with 0xA9 at once.
void Server::onTowRequest(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeTowRequest(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed tow request");
  Session* target = sessionOf(msg->station);
  const ShipInfo* bi = target && target->hasState ? mines_.ship(target->state.shipType) : nullptr;
  const bool combat = cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll;  // no winch (FUN_004604a0)
  if (!target || target == &sender || !sender.hasState || !bi || combat || sender.destroyed || target->destroyed ||
      sender.dockedWith || target->dockedWith || sender.towing || sender.towedBy || target->towing || target->towedBy ||
      nowMs - sender.towReleaseMs < 4000 || !towerReady(sender.state) || !towable(target->state) ||
      !towReach(sender.state, target->state, *bi)) {
    ++refusedTows_;
    t_.send(sender.conn, encode(TowAnswer{msg->station, false}), Delivery::Reliable);
    return;
  }
  sender.towAsked = target->station;
  sender.towAskedMs = nowMs;
  t_.send(target->conn, encode(TowRequest{sender.station}), Delivery::Reliable);
}

// 0xA8 / 0xA9: only as the answer to a request of that station younger than 12000 ms (its wait 10000 ms + the way);
// accepted only if the answering one is still towable (FUN_004c30f0) - then the pair exists. An acceptance the server
// refuses unhooks the answering one again (0x2D from the asker).
void Server::onTowAnswer(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeTowAnswer(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed tow answer");
  Session* asker = sessionOf(msg->station);
  if (!asker || asker->towAsked != sender.station || nowMs - asker->towAskedMs > 12000) {
    ++refusedTows_;
    if (msg->accept) t_.send(sender.conn, encode(TowRelease{msg->station}), Delivery::Reliable);
    return;
  }
  asker->towAsked = 0;
  bool accept = msg->accept;
  if (accept && (!sender.hasState || !towable(sender.state) || sender.towing || sender.towedBy || asker->towing ||
                 asker->towedBy || sender.dockedWith || asker->dockedWith)) {
    ++refusedTows_;
    accept = false;
    t_.send(sender.conn, encode(TowRelease{asker->station}), Delivery::Reliable);
  }
  if (accept) {
    asker->towing = sender.station;
    asker->towScored = false;  // a new tow may bring its points once
    sender.towedBy = asker->station;
    sender.towedSinceMs = nowMs;
  }
  t_.send(asker->conn, encode(TowAnswer{sender.station, accept}), Delivery::Reliable);
}

// 0x2D (FUN_004ac8c0 from FUN_004c3340): the sender unhooks its towed one (station); relayed to all others with the
// sender as the station (FUN_004a5120: the towed one unhooks, kingpin copies lose their target). Also without a pair
// (the towed one may have left first); the pause starts.
void Server::onTowRelease(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeTowRelease(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed tow release");
  Session* towed = sessionOf(msg->station);
  if (!towed || towed == &sender) {
    ++refusedTows_;
    return;
  }
  if (sender.towing == towed->station) sender.towing = 0;
  if (towed->towedBy == sender.station) {
    towed->towedBy = 0;
    towed->towEndedBy = sender.station;
    towed->towEndedMs = nowMs;
  }
  sender.towAsked = 0;
  sender.towReleaseMs = nowMs;
  for (auto& [conn, other] : sessions_)
    if (other.loggedIn && &other != &sender)
      t_.send(other.conn, encode(TowRelease{sender.station}), Delivery::Reliable);
}

// A276: original 0x01 with exit code 3 (Game_ExitWorld FUN_00472530: docked into city byte 4 =;
// the original server case 3: current city = byte 4, then the message to
// all). Every receiver (FUN_004a33c0) towed by that station whose home is that city takes the penalty
// FUN_004c3920(0x1E if the home is at war with any city 1..6 (FUN_004bff90), else 0x1D, rank of the own points
//), then follows into the city (DAT_00603bfc = 0, FUN_00534950(city - 1)). Own: the sender must be at that city
// (full game, started); the server books the penalty itself and ends the tow pair; relayed to all others.
void Server::onCityEntered(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeCityEntered(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed city entry");
  const int city = msg->city;
  if (cfg_.combat() || !sender.started || !sender.hasState || !nearCity(sender, city)) {
    ++refusedCityEntries_;
    return;
  }
  Session* towed = sender.towing ? sessionOf(sender.towing) : nullptr;
  if (towed && towed->towedBy == sender.station) {
    if (towed->player.city == city && scores_.loaded()) {
      bool war = false;
      for (int k = 1; k <= 6; ++k) war = war || cityWar(k, city);  // FUN_004c3760(k): city(k) + home
      addScore(*towed, war ? 0x1E : 0x1D, scores_.rankOf(uint32_t(std::max(towed->player.score, 0))), false);
    }
    ++towedIntoCity_;
    towed->towedBy = 0;
    towed->towEndedBy = sender.station;
    towed->towEndedMs = lastNowMs_;
    sender.towing = 0;
    sender.towAsked = 0;
  }
  // A215: exit code 3 is the original 0x01 at the receivers (FUN_004a33c0) - his torpedo copies explode
  ownerGoneWeapons(sender, lastNowMs_);
  sender.inCity = city;  // A54: the agents' room of this city uses the radio without the jammer
  sender.player.currentCity = city;  // A276: the original server case 3 = city, column CurrentCity
  try {
    players_.update(sender.player);
  } catch (const db::Error&) {
    // kept in memory, saved again at logout
  }
  for (auto& [conn, other] : sessions_)
    if (other.loggedIn && !other.closing && &other != &sender)
      t_.send(other.conn, encode(CityEntered{sender.station, uint8_t(city)}), Delivery::Reliable);
}

void Server::endTow(Session& session) {
  if (session.towing) {
    if (Session* towed = sessionOf(session.towing); towed && towed->towedBy == session.station) {
      towed->towedBy = 0;
      towed->towEndedBy = session.station;
      towed->towEndedMs = lastNowMs_;
    }
    for (auto& [conn, other] : sessions_)
      if (other.loggedIn && &other != &session)
        t_.send(other.conn, encode(TowRelease{session.station}), Delivery::Reliable);
    session.towing = 0;
  }
  if (session.towedBy) {
    if (Session* tower = sessionOf(session.towedBy); tower && tower->towing == session.station) tower->towing = 0;
    session.towedBy = 0;
  }
  session.towAsked = 0;
}

// A221: the inventory lives on the server like the original's CargoSpace / Account, but the
// server also checks every change with the game's rules (game/inventory.h): the cargo space of the class, known items,
// artifacts only from verified pickups and their used time never lower than the server's.
CityInfo Server::cityInfo() {
  CityInfo ci;
  store("read the members per city", Retry::NoRetry, [&] {
    const auto members = players_.membersPerCity(cfg_.gameMode);
    for (int c = 1; c <= 4; ++c) ci.members[c] = members[size_t(c)];
  });
  for (const auto& [conn, session] : sessions_)
    if (session.loggedIn && session.player.city >= 1 && session.player.city <= 4) ++ci.online[session.player.city];
  return ci;
}

// the original server: to every other station with the channel in one of its six memories; channel 1 only
// to stations that know the sender, city channels by home city or descrambler (Radio::reaches). Own check like the
// client (Radio::maySend, FUN_0041cc80): channels the sender cannot talk on are refused (counted, not relayed).
// Descrambler state (0x3C) and the sender's jammer are checked since A241.
// A284: one bucket per player for what a human types (ChatSay, ChatPrivate, ChatFind, ReportPlayer); the
// original server relays without a limit, the original client sends only on an input
bool Server::chatAllowed(const Session& session) {
  if (chatBuckets_.size() > 4096)
    std::erase_if(chatBuckets_, [&](const auto& bucket) {  // full again: forgotten
      return lastNowMs_ - bucket.second.lastMs > int64_t(cfg_.chatBurst) * 60000 / cfg_.chatPerMinute;
    });
  if (chatBuckets_[session.player.name].take(lastNowMs_, cfg_.chatPerMinute, cfg_.chatBurst)) return true;
  ++refusedChatFlood_;
  return false;
}

void Server::onChatSay(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeChatSay(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed chat");
  if (!chatAllowed(sender)) return;
  // own (A238): a private room (from 1001) only by its members; own (A241): a jammed sender only on channel 3
  // (World::radioCommit / Radio_BeginInput FUN_0041cc80 with DAT_00603b64); A54: not while in a city - the
  // agents' room (CHAT_CIT / CHAT_PIR, DAT_005dbd44 != 0) ignores the jammer (FUN_0041cc80: DAT_00603b64 && !DAT_005dbd44)
  // A242: the trade dialog may
  if (!sarac::Radio::maySend(msg->channel, sender.player.city) ||
      (msg->channel > 1000 && !inRoom(msg->channel, sender.station)) ||
      (msg->channel != 3 && !tradeRooms_.count(msg->channel) && !sender.inCity && chatJammed(sender))) {
    ++refusedChat_;
    return;
  }
  const auto relay = encode(ChatRelay{msg->channel, sender.station, sender.player.name, msg->text});
  // A239: checked by reports
  said_.push_back({sender.station, sender.player.name, msg->channel, msg->text, lastNowMs_});
  while (said_.size() > kHistoryMax || (!said_.empty() && lastNowMs_ - said_.front().atMs > kHistoryMs)) said_.pop_front();
  for (auto& [id, receiver] : sessions_) {
    if (&receiver == &sender || !receiver.loggedIn || !receiver.station) continue;
    if (std::find(receiver.chatChannels.begin(), receiver.chatChannels.end(), msg->channel) ==
        receiver.chatChannels.end())
      continue;
    if (msg->channel > 1000 && !inRoom(msg->channel, receiver.station)) continue;  // own (A238): room members only
    const bool knows = receiver.sent.count(sender.station) != 0;
    if (!sarac::Radio::reaches(msg->channel, sender.player.city, receiver.player.city, knows, hasDescrambler(receiver)))
      continue;
    t_.send(receiver.conn, relay, Delivery::Reliable);
  }
}

// Original 0x93 / 0x94: the server stores what the client sends (name of the reported player and lines from the client)
// and writes the report when all packets are in (the original server).
// Own (anti-manipulation, A239): one report per kReportGapMs; the reported player is taken from the server's record of
// relayed messages (his station must have spoken there, his name is the server's); every quoted line "name : text"
// is compared with that record: a '>' line must be a message of the reported player, other lines of anybody;
// unconfirmed lines are written with '?' instead of ' ' / '>'; no confirmed '>' line -> refused (refusedReports)
void Server::onReportPlayer(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto msg = decodeReportPlayer(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed report");
  if (!chatAllowed(sender)) return;
  if (nowMs - sender.lastReportMs < kReportGapMs || msg->station == sender.station || msg->lines.empty()) {
    ++refusedReports_;
    return;
  }
  std::string about;
  for (const Said& entry : said_)
    if (entry.station == msg->station) about = entry.name;  // the latest name of that station
  if (about.empty()) {
    ++refusedReports_;
    return;
  }
  auto said = [&](const std::string& line, bool reported) {
    for (const Said& entry : said_)
      if ((!reported || (entry.station == msg->station && entry.name == about)) &&
          line == entry.name + " : " + entry.text)
        return true;
    return false;
  };
  std::vector<std::string> lines;
  bool confirmed = false;
  for (size_t i = 0; i < msg->lines.size(); ++i) {
    const std::string& line = msg->lines[i];
    if (i == 0 && (line.empty() || line[0] != '>')) {  // FUN_004e5810: the channel line "Kanal n \"name\"" first
      lines.push_back(line);
      continue;
    }
    const bool mark = !line.empty() && line[0] == '>';
    const std::string body = mark ? line.substr(1) : line;
    const bool ok = said(body, mark);
    confirmed = confirmed || (mark && ok);
    lines.push_back(ok ? line : "?" + body);  // written as "?..." (the file adds ' ' only to lines without '>')
  }
  if (!confirmed) {
    ++refusedReports_;
    return;
  }
  sender.lastReportMs = nowMs;
  if (reports_.write(sender.player.name, about, msg->subject, lines, wallSeconds)) ++reportsWritten_;
}

// the original server: the stations in order, the asker skipped; the first with the name (strncmp 0x20)
// answers 0xB4 with its station when its memories 4 / 5 (private room and trade room, set by 0x16) are
// free, else 0xB5 with 1; nobody: 0xB5 with 0
void Server::onChatFind(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeChatFind(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed chat find");
  if (!chatAllowed(sender)) return;
  // own (anti-manipulation): in a combat game the search field takes no input (FUN_004e7b50: DAT_0063971c &
  // 0x80 -> 60 = 0), so button 61 stays grey and no 0xB3 can come from the client
  if (cfg_.combat()) {
    ++refusedChat_;
    return;
  }
  std::vector<const Session*> online;
  for (const auto& [id, candidate] : sessions_)
    if (candidate.loggedIn && candidate.station && &candidate != &sender) online.push_back(&candidate);
  std::sort(online.begin(), online.end(),
            [](const Session* left, const Session* right) { return left->station < right->station; });
  for (const Session* x : online)
    if (x->player.name.compare(0, 32, msg->name) == 0) {
      if (x->chatChannels[4] || x->chatChannels[5]) t_.send(sender.conn, encode(ChatNotFound{1}), Delivery::Reliable);
      else t_.send(sender.conn, encode(ChatFound{x->station}), Delivery::Reliable);
      return;
    }
  t_.send(sender.conn, encode(ChatNotFound{0}), Delivery::Reliable);
}

// Original 0x16 stores any slot <= 5 / channel. Own (anti-manipulation, A238):
// memories 0..3 only below 1000 (the number input takes 3 digits, FUN_0041d440), memory 4 only 0 or a room the station
// is in (no listening to foreign private chats), memory 5 only its trade room (A242)
void Server::onChatChannel(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeChatChannel(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed chat channel");
  // A238 / A242: memory 4 only a private room of the station, memory 5 only its trade room (docked pair)
  const bool trade = tradeRooms_.count(msg->channel) != 0;
  const bool ok = msg->slot < 4    ? msg->channel < 1000
                  : msg->slot == 4 ? (msg->channel == 0 || (inRoom(msg->channel, sender.station) && !trade))
                                   : (msg->channel == 0 || (inRoom(msg->channel, sender.station) && trade));
  if (!ok) {
    ++refusedChat_;
    return;
  }
  sender.chatChannels[msg->slot] = msg->channel;
}

// Own (anti-manipulation, A241), the client's rule DAT_00603b64 (FUN_0041f230): the own jammer runs, or a fresh report
// of another SARAC at sea with its jammer is closer than 100000 (FUN_00526660, 3D distance FUN_0054d600, wrapped)
bool Server::chatJammed(const Session& session) const {
  if (!session.hasState) return false;
  if (session.state.flags & SubState::Jammer) return true;
  for (const auto& [id, other] : sessions_) {
    if (&other == &session || !other.loggedIn || !other.hasState || !(other.state.flags & SubState::Jammer)) continue;
    if (lastNowMs_ - other.lastAcceptMs > kJamFreshMs) continue;
    const double dx = wrapDelta(session.state.pos[0], other.state.pos[0]),
                 dy = double(other.state.pos[1]) - session.state.pos[1],
                 dz = wrapDelta(session.state.pos[2], other.state.pos[2]);
    if (std::sqrt(dx * dx + dy * dy + dz * dz) < 100000.0) return true;
  }
  return false;
}

// Original 0x3C stores the client's word. Own (A241): the server takes it
// from its own copy of the inventory - FUN_00416c60, an item of type 0x27 (RADIO_DESCRAMBLER) anywhere in the cargo
bool Server::hasDescrambler(const Session& session) const {
  for (const inv::Item& item : session.items)
    if (const CatalogItem* it = game_.catalog().find(item.id); it && it->keyword == "RADIO_DESCRAMBLER") return true;
  return false;
}

bool Server::inRoom(uint16_t room, uint16_t station) const {
  auto it = rooms_.find(room);
  return it != rooms_.end() && station != 0 &&
         std::find(it->second.begin(), it->second.end(), station) != it->second.end();
}

bool Server::takeInvite(uint16_t from, uint16_t to, uint16_t room, int64_t nowMs) {
  invites_.erase(std::remove_if(invites_.begin(), invites_.end(),
                                [&](const Invite& invite) { return nowMs - invite.atMs > kInviteMs; }),
                 invites_.end());
  for (auto it = invites_.begin(); it != invites_.end(); ++it)
    if (it->from == from && it->to == to && it->room == room) {
      invites_.erase(it);
      return true;
    }
  return false;
}

Server::Session* Server::sessionAt(uint16_t station) {
  for (auto& [id, candidate] : sessions_)
    if (candidate.loggedIn && candidate.station == station) return &candidate;
  return nullptr;
}

// the original server (full game, rooms of up to 8): the receiver must exist (else kind 1 back);
// kind 0 / 6 with a room: the sender joins (0xB1 of him to the members, of every member to him), then forwarded;
// without a room: a new one with both, kind 0 back to the sender (with the receiver's station) and to the receiver
// (with the sender's), 0xB1 each way; kind 3 (invitation): full room -> kind 4 back, else the sender's name added and
// forwarded; kind 5: out of the room (leaveRoom); kind 7: room deleted; every other kind forwarded with the sender's
// station. Before every kind (decomp 0x2b5f1..): receiver unknown -> kind 1 back; receiver's own jammer
// (the original server, status bit 7 here) -> kind 2 back with room 0 and nothing else happens. OpenSARAC
// keeps kind 5 out of this (its receiver field is the leaver himself, FUN_0041eab0: the original would answer a
// jammed leaver with kind 2 and keep him in the room).
// Own (anti-manipulation, A238; the original trusts the client): kind 0 / 2 only as the answer to an invitation the
// server forwarded (kind 3 from the receiver to the sender, same room, <= 15 s), joining a room only when the inviter
// is in it; kind 3 with a room only from a member; kind 5 only from a member; kinds 1 / 4 are server answers (refused,
// refusedPrivate). Kinds 6 / 7: the trade room of a docked pair (A242, see onTradeRoom)
void Server::onChatPrivate(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeChatPrivate(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed private chat");
  if (!chatAllowed(sender)) return;
  auto send = [&](Session& to, const ChatPrivate& chat) { t_.send(to.conn, encode(chat), Delivery::Reliable); };
  auto member = [&](Session& to, const Session& who, bool joined) {
    t_.send(to.conn, encode(ChatMember{who.station, uint8_t(joined), who.player.name}), Delivery::Reliable);
  };
  auto add = [](std::array<uint16_t, 8>& members, uint16_t st) {
    for (uint16_t& x : members)
      if (x == 0) {
        x = st;
        break;
      }
  };
  auto refuse = [&] { ++refusedPrivate_; };
  if (msg->kind == 1 || msg->kind == 4) return refuse();
  if (msg->kind == 6 || msg->kind == 7) return onTradeRoom(sender, *msg);
  // A242: a trade room is neither joined, invited to nor left like a private room
  if (msg->room != 0 && tradeRooms_.count(msg->room)) return refuse();
  if (msg->kind == 5) {  // the receiver field carries the leaver's own station (FUN_0041eab0); only the room counts
    if (!inRoom(msg->room, sender.station)) return refuse();
    leaveRoom(sender, msg->room);
    return;
  }
  Session* to = sessionAt(msg->station);
  if (!to) return send(sender, ChatPrivate{msg->station, 1, 0, {}});
  if (to == &sender) return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) return send(sender, ChatPrivate{to->station, 2, 0, {}});
  auto room = rooms_.find(msg->room);
  if (msg->kind == 2) {  // refusal of an invitation (FUN_0041ebb0 kind 3 -> 2)
    if (!takeInvite(to->station, sender.station, msg->room, nowMs)) return refuse();
    return send(*to, ChatPrivate{sender.station, 2, msg->room, {}});
  }
  if (msg->kind == 0) {
    if (!takeInvite(to->station, sender.station, msg->room, nowMs)) return refuse();
    if (msg->room != 0 && !inRoom(msg->room, to->station)) return refuse();
    if (msg->room != 0) {
      if (room == rooms_.end()) return;
      for (uint16_t st : room->second)
        if (Session* x = st ? sessionAt(st) : nullptr) {
          member(*x, sender, true);
          member(sender, *x, true);
        }
      add(room->second, sender.station);
      return send(*to, ChatPrivate{sender.station, msg->kind, msg->room, {}});
    }
    lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
    std::array<uint16_t, 8> members{};
    add(members, sender.station);
    add(members, to->station);
    rooms_[uint16_t(lastRoom_)] = members;
    send(sender, ChatPrivate{to->station, msg->kind, uint16_t(lastRoom_), {}});
    send(*to, ChatPrivate{sender.station, msg->kind, uint16_t(lastRoom_), {}});
    member(*to, sender, true);
    member(sender, *to, true);
    return;
  }
  if (msg->kind == 3) {
    if (msg->room != 0 && !inRoom(msg->room, sender.station)) return refuse();
    if (chatJammed(sender)) return refuse();  // A241: Chat_OpenPrivate FUN_004e4b00 needs DAT_00603b64 == 0
    if (msg->room != 0 && room != rooms_.end() &&
        std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }) == kRoomSize)
      return send(sender, ChatPrivate{msg->station, 4, msg->room, {}});  // full: kind 4 back, nothing forwarded
    invites_.push_back({sender.station, to->station, msg->room, nowMs});  // only invitations that were forwarded count
    return send(*to, ChatPrivate{sender.station, 3, msg->room, sender.player.name});
  }
}

// Trade room of two docked SARACs (dialog 0x36 React6 FUN_004ed820; client FUN_0041ebb0 cases 6 / 7):
// - Player_DockRequested FUN_004c0130 (the asked one, after 0x1D) runs case 6 with room 0 locally -> 0x17 kind 6 room 0
//   to the partner; the original server treats 6 like 0: a new room with both, kind 6 with the room to both (each
//   with the other's station), 0xB1 each way; the receiver's own jammer -> kind 2 back (the original server, every kind)
// - Player_ToggleDockingDevice FUN_004bef40 (device in) sends kind 7 with the room to the partner and runs case 7
//   locally; the server deletes the room and forwards kind 7 (the client leaves memory 5)
// Own (anti-manipulation, A242; the original only needs the receiver): kind 6 only without a room and only within the
// docked pair the server holds (0x1C / 0x1D), neither in a trade room yet; kind 7 only by a member of a trade room.
// Undocking (0xB8, destruction, logout) deletes the room as well and sends kind 7 to the members still online.
void Server::onTradeRoom(Session& sender, const ChatPrivate& msg) {
  auto refuse = [&] { ++refusedPrivate_; };
  if (msg.kind == 7) {
    if (!tradeRooms_.count(msg.room) || !inRoom(msg.room, sender.station)) return refuse();
    closeTradeRoom(msg.room, sender.station);
    return;
  }
  Session* to = sessionAt(msg.station);
  if (msg.room != 0 || !to || to == &sender || sender.dockedWith != to->station || to->dockedWith != sender.station ||
      tradeRoomOf(sender.station) || tradeRoomOf(to->station))
    return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) {
    t_.send(sender.conn, encode(ChatPrivate{to->station, 2, 0, {}}), Delivery::Reliable);
    return;
  }
  lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
  const uint16_t id = uint16_t(lastRoom_);
  rooms_[id] = {sender.station, to->station, 0, 0, 0, 0, 0, 0};
  tradeRooms_.insert(id);
  t_.send(sender.conn, encode(ChatPrivate{to->station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatPrivate{sender.station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatMember{sender.station, 1, sender.player.name}), Delivery::Reliable);
  t_.send(sender.conn, encode(ChatMember{to->station, 1, to->player.name}), Delivery::Reliable);
}

uint16_t Server::tradeRoomOf(uint16_t station) const {
  for (uint16_t id : tradeRooms_)
    if (inRoom(id, station)) return id;
  return 0;
}

// the room goes; kind 7 (with the leaver's station) to every other member online, memory 5 of all cleared. leaver 0
// (undocked by the server): every member gets it with the other one's station
void Server::closeTradeRoom(uint16_t id, uint16_t leaver) {
  auto room = rooms_.find(id);
  if (room == rooms_.end()) return;
  const auto members = room->second;
  for (uint16_t st : members)
    if (Session* x = st ? sessionAt(st) : nullptr) {
      if (x->chatChannels[5] == id) x->chatChannels[5] = 0;
      if (st == leaver) continue;
      uint16_t from = leaver;
      for (uint16_t memberStation : members)
        if (!from && memberStation && memberStation != st) from = memberStation;
      t_.send(x->conn, encode(ChatPrivate{from, 7, id, {}}), Delivery::Reliable);
    }
  rooms_.erase(room);
  tradeRooms_.erase(id);
}

// Original 0x2F..0x34 (trade of a docked pair, React6): relayed to the station in the message, unchecked - the
// clients move items and credits themselves. Own (anti-manipulation, A243):
// - only within the docked pair the server holds (0x1C / 0x1D)
// - offered / given items must be in the sender's inventory copy of the server and go out as the server has
//   them (fill, damage, upgrades, ...); credits 1..account; one give at a time per sender, answered within 12000 ms
//   (the sender's own timeout, FUN_004ed820 0x2EE1)
// - an answer only from the receiver of a pending give; "taken" moves the item / credits on the server: the item
//   leaves the sender's copy (so an artifact cannot come back with his next cargo report, mergeArtifacts) and counts
//   as picked up for the receiver; credits move between the accounts
void Server::onTrade(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeTrade(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed trade");
  auto refuse = [&] { ++refusedTrade_; };
  std::erase_if(trades_, [&](const PendingTrade& trade) { return nowMs - trade.ms > kTradeAnswerMs; });
  Session* to = sessionAt(msg->station);
  if (!to || to == &sender || sender.dockedWith != to->station || to->dockedWith != sender.station) return refuse();
  Trade out = *msg;
  out.station = sender.station;
  auto forward = [&] { t_.send(to->conn, encode(out), Delivery::Reliable); };
  switch (msg->kind) {
    case 0:    // offer item
    case 3: {  // give item
      const inv::Item want{msg->item.bay,  msg->item.id,     msg->item.state,    msg->item.fill,
                           msg->item.ammo, msg->item.damage, msg->item.upgrades, msg->item.packed};
      auto it =
          std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) { return item == want; });
      if (it == sender.items.end())  // any bay: the client may have moved it since its last cargo report
        it = std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) {
          return item.id == want.id && item.fill == want.fill && item.ammo == want.ammo && item.damage == want.damage &&
                 item.upgrades == want.upgrades && item.packed == want.packed;
        });
      if (it == sender.items.end()) return refuse();
      if (msg->kind == 3) {
        if (std::any_of(trades_.begin(), trades_.end(),
                        [&](const PendingTrade& trade) { return trade.from == sender.station; }))
          return refuse();
        trades_.push_back({sender.station, to->station, false, 0, *it, nowMs});
      }
      out.amount = 0;
      out.item = toCargo(0, 0, {*it}).items[0];
      return forward();
    }
    case 1:    // offer credits
    case 4:    // give credits
      if (msg->amount <= 0 || msg->amount > sender.player.account) return refuse();
      if (msg->kind == 4) {
        if (std::any_of(trades_.begin(), trades_.end(),
                        [&](const PendingTrade& trade) { return trade.from == sender.station; }))
          return refuse();
        trades_.push_back({sender.station, to->station, true, msg->amount, {}, nowMs});
      }
      out.item = {};
      return forward();
    case 2:
      out.amount = 0;
      out.item = {};
      return forward();
    default: {  // 5: answer of the receiver
      auto pending = std::find_if(trades_.begin(), trades_.end(), [&](const PendingTrade& trade) {
        return trade.from == to->station && trade.to == sender.station;
      });
      const bool item = msg->answer == 1, credits = msg->answer == 4, no = msg->answer == 2 || msg->answer == 8;
      if (pending == trades_.end() || (!item && !credits && !no) || (item && pending->credits) ||
          (credits && !pending->credits))
        return refuse();
      if (item) {
        auto it = std::find(to->items.begin(), to->items.end(), pending->item);
        if (it != to->items.end()) to->items.erase(it);
        grant(sender, pending->item);  // handed out by the server
        saveCargo(*to);
      } else if (credits) {
        to->player.account -= pending->amount;
        sender.player.account += pending->amount;
        saveCargo(*to);
        saveCargo(sender);
      }
      trades_.erase(pending);
      out.amount = 0;
      out.item = {};
      ++tradesDone_;
      return forward();
    }
  }
}

// kind 5 / the original server: the station leaves; one member left -> he gets kind 5 (and leaves as well,
// FUN_0041ebb0) plus 0xB2; none -> the room is deleted; more -> 0xB2 to each
void Server::leaveRoom(Session& session, uint16_t roomId) {
  auto room = rooms_.find(roomId);
  if (room == rooms_.end()) return;
  for (uint16_t& x : room->second)
    if (x == session.station) {
      x = 0;
      break;
    }
  if (session.chatChannels[4] == roomId) session.chatChannels[4] = 0;  // own (A238): no more listening after leaving
  std::vector<Session*> rest;
  for (uint16_t st : room->second)
    if (Session* x = st ? sessionAt(st) : nullptr) rest.push_back(x);
  const int count = int(std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }));
  const auto left = encode(ChatMember{session.station, 0, session.player.name});
  if (count == 0) {
    rooms_.erase(room);
    return;
  }
  if (count == 1) {
    for (Session* x : rest) {
      t_.send(x->conn, encode(ChatPrivate{session.station, 5, roomId, {}}), Delivery::Reliable);
      t_.send(x->conn, left, Delivery::Reliable);
    }
    return;
  }
  for (Session* x : rest) t_.send(x->conn, left, Delivery::Reliable);
}

}  // namespace sarac::server
