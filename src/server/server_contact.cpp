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

void Server::reject(Session& s, int reason, const std::string& text) {
  t_.send(s.conn, encode(Reject{static_cast<RejectReason>(reason), text}), Delivery::Reliable);
  s.closing = true;
  dropQueue_.push_back(s.conn);
}

Server::Session* Server::sessionOf(uint16_t st) {
  const Session* o = station(st);
  return o ? &sessions_.at(o->conn) : nullptr;
}

void Server::undockPair(Session& s) {
  std::erase_if(trades_, [&](const PendingTrade& t) { return t.from == s.station || t.to == s.station; });  // A243
  if (const uint16_t id = tradeRoomOf(s.station)) closeTradeRoom(id, 0);  // A242
  if (Session* p = sessionOf(s.dockedWith)) {
    if (p->dockedWith == s.station) {
      t_.send(p->conn, encode(DockRelease{s.station}), Delivery::Reliable);
      p->dockedWith = 0;
    }
  }
  t_.send(s.conn, encode(DockRelease{s.dockedWith}), Delivery::Reliable);
  s.dockedWith = 0;
}

// Original 0x1C (FUN_004ac420 from Player_DockToPlayer): relayed to the asked station. Own (A220): only with
// both docking devices out, no capsule, contact and the nose-to-nose pose the server computes from the asker's report;
// neither may be docked to somebody else.
void Server::onDockRequest(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock request");
  Session* t = sessionOf(m->station);
  const ShipInfo* ai = s.hasState ? mines_.ship(s.state.shipType) : nullptr;
  const ShipInfo* bi = t && t->hasState ? mines_.ship(t->state.shipType) : nullptr;
  if (!t || t == &s || !ai || !bi || s.dockedWith || (t->dockedWith && t->dockedWith != s.station) ||
      !dockPlausible(s.state, *ai, t->state, *bi, *m, cfg_.dockContactSlackCm, cfg_.dockPosSlackCm)) {
    ++refusedDocks_;
    return;
  }
  s.dockAsked = t->station;
  s.dockAskedMs = nowMs;
  std::copy(std::begin(m->pos), std::end(m->pos), s.dockAskedPos);
  DockRequest out = *m;
  out.station = s.station;
  t_.send(t->conn, encode(out), Delivery::Reliable);
}

// Original 0x1D (FUN_004ac480): only as the answer to a request of that station younger than 5000 ms (its wait 3000 ms
// plus the way there and back, A220) or within the docked pair; the pair is docked from now on
void Server::onDockAccept(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockAccept(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock accept");
  Session* a = sessionOf(m->station);
  const bool asked = a && a->dockAsked == s.station && nowMs - a->dockAskedMs <= 5000;
  const bool pair = a && a->dockedWith == s.station && s.dockedWith == a->station;
  if (!asked && !pair) {
    ++refusedDocks_;
    return;
  }
  if (asked) {
    a->dockAsked = 0;
    a->dockedWith = s.station;
    s.dockedWith = a->station;
    std::copy(std::begin(a->state.pos), std::end(a->state.pos), a->dockPos);
    std::copy(std::begin(a->dockAskedPos), std::end(a->dockAskedPos), s.dockPos);
  }
  t_.send(a->conn, encode(DockAccept{s.station}), Delivery::Reliable);
}

// Original 0xB8 (FUN_004ae570 from FUN_004c06e0): only within the docked pair
void Server::onDockRelease(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeDockRelease(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock release");
  Session* p = sessionOf(m->station);
  if (!p || s.dockedWith != p->station || p->dockedWith != s.station) {
    ++refusedDocks_;
    return;
  }
  s.dockedWith = 0;
  p->dockedWith = 0;
  std::erase_if(trades_, [&](const PendingTrade& t) { return t.from == s.station || t.to == s.station; });  // A243
  if (const uint16_t id = tradeRoomOf(s.station)) closeTradeRoom(id, 0);  // A242
  t_.send(p->conn, encode(DockRelease{s.station}), Delivery::Reliable);
}

// A223: the winch tow. Original 0xA7 / 0xA8 / 0xA9 relayed to one, 0x2D to all, unchecked;
// OpenSARAC checks the client's rules on the last accepted reports (server/ram_check.h) and keeps the pairs: a request
// only from a tower ready (FUN_004c3190) to a towable SARAC (FUN_00528cb0) within the kingpin's reach, neither docked,
// towing nor towed, 4000 ms after the tower's last release; a refused request is answered with 0xA9 at once.
void Server::onTowRequest(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow request");
  Session* t = sessionOf(m->station);
  const ShipInfo* bi = t && t->hasState ? mines_.ship(t->state.shipType) : nullptr;
  const bool combat = cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll;  // no winch (FUN_004604a0)
  if (!t || t == &s || !s.hasState || !bi || combat || s.destroyed || t->destroyed || s.dockedWith || t->dockedWith ||
      s.towing || s.towedBy || t->towing || t->towedBy || nowMs - s.towReleaseMs < 4000 || !towerReady(s.state) ||
      !towable(t->state) || !towReach(s.state, t->state, *bi)) {
    ++refusedTows_;
    t_.send(s.conn, encode(TowAnswer{m->station, false}), Delivery::Reliable);
    return;
  }
  s.towAsked = t->station;
  s.towAskedMs = nowMs;
  t_.send(t->conn, encode(TowRequest{s.station}), Delivery::Reliable);
}

// 0xA8 / 0xA9: only as the answer to a request of that station younger than 12000 ms (its wait 10000 ms + the way);
// accepted only if the answering one is still towable (FUN_004c30f0) - then the pair exists. An acceptance the server
// refuses unhooks the answering one again (0x2D from the asker).
void Server::onTowAnswer(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowAnswer(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow answer");
  Session* a = sessionOf(m->station);
  if (!a || a->towAsked != s.station || nowMs - a->towAskedMs > 12000) {
    ++refusedTows_;
    if (m->accept) t_.send(s.conn, encode(TowRelease{m->station}), Delivery::Reliable);
    return;
  }
  a->towAsked = 0;
  bool accept = m->accept;
  if (accept && (!s.hasState || !towable(s.state) || s.towing || s.towedBy || a->towing || a->towedBy ||
                 s.dockedWith || a->dockedWith)) {
    ++refusedTows_;
    accept = false;
    t_.send(s.conn, encode(TowRelease{a->station}), Delivery::Reliable);
  }
  if (accept) {
    a->towing = s.station;
    a->towScored = false;  // a new tow may bring its points once
    s.towedBy = a->station;
    s.towedSinceMs = nowMs;
  }
  t_.send(a->conn, encode(TowAnswer{s.station, accept}), Delivery::Reliable);
}

// 0x2D (FUN_004ac8c0 from FUN_004c3340): the sender unhooks its towed one (station); relayed to all others with the
// sender as the station (FUN_004a5120: the towed one unhooks, kingpin copies lose their target). Also without a pair
// (the towed one may have left first); the pause starts.
void Server::onTowRelease(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowRelease(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow release");
  Session* b = sessionOf(m->station);
  if (!b || b == &s) {
    ++refusedTows_;
    return;
  }
  if (s.towing == b->station) s.towing = 0;
  if (b->towedBy == s.station) {
    b->towedBy = 0;
    b->towEndedBy = s.station;
    b->towEndedMs = nowMs;
  }
  s.towAsked = 0;
  s.towReleaseMs = nowMs;
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(o.conn, encode(TowRelease{s.station}), Delivery::Reliable);
}

// A276: original 0x01 with exit code 3 (Game_ExitWorld FUN_00472530: docked into city byte 4 =;
// the original server case 3: current city = byte 4, then the message to
// all). Every receiver (FUN_004a33c0) towed by that station whose home is that city takes the penalty
// FUN_004c3920(0x1E if the home is at war with any city 1..6 (FUN_004bff90), else 0x1D, rank of the own points
//), then follows into the city (DAT_00603bfc = 0, FUN_00534950(city - 1)). Own: the sender must be at that city
// (full game, started); the server books the penalty itself and ends the tow pair; relayed to all others.
void Server::onCityEntered(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeCityEntered(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed city entry");
  const int city = m->city;
  if (cfg_.combat() || !s.started || !s.hasState || !nearCity(s, city)) {
    ++refusedCityEntries_;
    return;
  }
  Session* b = s.towing ? sessionOf(s.towing) : nullptr;
  if (b && b->towedBy == s.station) {
    if (b->player.city == city && scores_.loaded()) {
      bool war = false;
      for (int k = 1; k <= 6; ++k) war = war || cityWar(k, city);  // FUN_004c3760(k): city(k) + home
      addScore(*b, war ? 0x1E : 0x1D, scores_.rankOf(uint32_t(std::max(b->player.score, 0))), false);
    }
    ++towedIntoCity_;
    b->towedBy = 0;
    b->towEndedBy = s.station;
    b->towEndedMs = lastNowMs_;
    s.towing = 0;
    s.towAsked = 0;
  }
  // A215: exit code 3 is the original 0x01 at the receivers (FUN_004a33c0) - his torpedo copies explode
  ownerGoneWeapons(s, lastNowMs_);
  s.inCity = city;  // A54: the agents' room of this city uses the radio without the jammer
  s.player.currentCity = city;  // A276: the original server case 3 = city, column CurrentCity
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
    // kept in memory, saved again at logout
  }
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing && &o != &s) t_.send(o.conn, encode(CityEntered{s.station, uint8_t(city)}), Delivery::Reliable);
}

void Server::endTow(Session& s) {
  if (s.towing) {
    if (Session* b = sessionOf(s.towing); b && b->towedBy == s.station) {
      b->towedBy = 0;
      b->towEndedBy = s.station;
      b->towEndedMs = lastNowMs_;
    }
    for (auto& [c, o] : sessions_)
      if (o.loggedIn && &o != &s) t_.send(o.conn, encode(TowRelease{s.station}), Delivery::Reliable);
    s.towing = 0;
  }
  if (s.towedBy) {
    if (Session* a = sessionOf(s.towedBy); a && a->towing == s.station) a->towing = 0;
    s.towedBy = 0;
  }
  s.towAsked = 0;
}

// A221: the inventory lives on the server like the original's CargoSpace / Account, but the
// server also checks every change with the game's rules (game/inventory.h): the cargo space of the class, known items,
// artifacts only from verified pickups and their used time never lower than the server's.
CityInfo Server::cityInfo() {
  CityInfo ci;
  store("read the members per city", Retry::NoRetry, [&] {
    const auto n = players_.membersPerCity(cfg_.gameMode);
    for (int c = 1; c <= 4; ++c) ci.members[c] = n[size_t(c)];
  });
  for (const auto& [c, o] : sessions_)
    if (o.loggedIn && o.player.city >= 1 && o.player.city <= 4) ++ci.online[o.player.city];
  return ci;
}

// the original server: to every other station with the channel in one of its six memories; channel 1 only
// to stations that know the sender, city channels by home city or descrambler (Radio::reaches). Own check like the
// client (Radio::maySend, FUN_0041cc80): channels the sender cannot talk on are refused (counted, not relayed).
// Descrambler state (0x3C) and the sender's jammer are checked since A241.
// A284: one bucket per player for what a human types (ChatSay, ChatPrivate, ChatFind, ReportPlayer); the
// original server relays without a limit, the original client sends only on an input
bool Server::chatAllowed(const Session& s) {
  if (chatBuckets_.size() > 4096) std::erase_if(chatBuckets_, [&](const auto& e) {  // full again: forgotten
    return lastNowMs_ - e.second.lastMs > int64_t(cfg_.chatBurst) * 60000 / cfg_.chatPerMinute;
  });
  if (chatBuckets_[s.player.name].take(lastNowMs_, cfg_.chatPerMinute, cfg_.chatBurst)) return true;
  ++refusedChatFlood_;
  return false;
}

void Server::onChatSay(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatSay(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat");
  if (!chatAllowed(s)) return;
  // own (A238): a private room (from 1001) only by its members; own (A241): a jammed sender only on channel 3
  // (World::radioCommit / Radio_BeginInput FUN_0041cc80 with DAT_00603b64); A54: not while in a city - the
  // agents' room (CHAT_CIT / CHAT_PIR, DAT_005dbd44 != 0) ignores the jammer (FUN_0041cc80: DAT_00603b64 && !DAT_005dbd44)
  if (!sarac::Radio::maySend(m->channel, s.player.city) || (m->channel > 1000 && !inRoom(m->channel, s.station)) ||
      (m->channel != 3 && !tradeRooms_.count(m->channel) && !s.inCity && chatJammed(s))) {  // A242: the trade dialog may
    ++refusedChat_;
    return;
  }
  const auto relay = encode(ChatRelay{m->channel, s.station, s.player.name, m->text});
  said_.push_back({s.station, s.player.name, m->channel, m->text, lastNowMs_});  // A239: checked by reports
  while (said_.size() > kHistoryMax || (!said_.empty() && lastNowMs_ - said_.front().atMs > kHistoryMs)) said_.pop_front();
  for (auto& [id, r] : sessions_) {
    if (&r == &s || !r.loggedIn || !r.station) continue;
    if (std::find(r.chatChannels.begin(), r.chatChannels.end(), m->channel) == r.chatChannels.end()) continue;
    if (m->channel > 1000 && !inRoom(m->channel, r.station)) continue;  // own (A238): room members only
    const bool knows = r.sent.count(s.station) != 0;
    if (!sarac::Radio::reaches(m->channel, s.player.city, r.player.city, knows, hasDescrambler(r))) continue;
    t_.send(r.conn, relay, Delivery::Reliable);
  }
}

// Original 0x93 / 0x94: the server stores what the client sends (name of the reported player and lines from the client)
// and writes the report when all packets are in (the original server).
// Own (anti-manipulation, A239): one report per kReportGapMs; the reported player is taken from the server's record of
// relayed messages (his station must have spoken there, his name is the server's); every quoted line "name : text"
// is compared with that record: a '>' line must be a message of the reported player, other lines of anybody;
// unconfirmed lines are written with '?' instead of ' ' / '>'; no confirmed '>' line -> refused (refusedReports)
void Server::onReportPlayer(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeReportPlayer(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed report");
  if (!chatAllowed(s)) return;
  if (nowMs - s.lastReportMs < kReportGapMs || m->station == s.station || m->lines.empty()) {
    ++refusedReports_;
    return;
  }
  std::string about;
  for (const Said& w : said_)
    if (w.station == m->station) about = w.name;  // the latest name of that station
  if (about.empty()) {
    ++refusedReports_;
    return;
  }
  auto said = [&](const std::string& line, bool reported) {
    for (const Said& w : said_)
      if ((!reported || (w.station == m->station && w.name == about)) && line == w.name + " : " + w.text) return true;
    return false;
  };
  std::vector<std::string> lines;
  bool confirmed = false;
  for (size_t i = 0; i < m->lines.size(); ++i) {
    const std::string& l = m->lines[i];
    if (i == 0 && (l.empty() || l[0] != '>')) {  // FUN_004e5810: the channel line "Kanal n \"name\"" first
      lines.push_back(l);
      continue;
    }
    const bool mark = !l.empty() && l[0] == '>';
    const std::string body = mark ? l.substr(1) : l;
    const bool ok = said(body, mark);
    confirmed = confirmed || (mark && ok);
    lines.push_back(ok ? l : "?" + body);  // written as "?..." (the file adds ' ' only to lines without '>')
  }
  if (!confirmed) {
    ++refusedReports_;
    return;
  }
  s.lastReportMs = nowMs;
  if (reports_.write(s.player.name, about, m->subject, lines, wallSeconds)) ++reportsWritten_;
}

// the original server: the stations in order, the asker skipped; the first with the name (strncmp 0x20)
// answers 0xB4 with its station when its memories 4 / 5 (private room and trade room, set by 0x16) are
// free, else 0xB5 with 1; nobody: 0xB5 with 0
void Server::onChatFind(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatFind(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat find");
  if (!chatAllowed(s)) return;
  // own (anti-manipulation): in a combat game the search field takes no input (FUN_004e7b50: DAT_0063971c &
  // 0x80 -> 60 = 0), so button 61 stays grey and no 0xB3 can come from the client
  if (cfg_.combat()) {
    ++refusedChat_;
    return;
  }
  std::vector<const Session*> online;
  for (const auto& [id, x] : sessions_)
    if (x.loggedIn && x.station && &x != &s) online.push_back(&x);
  std::sort(online.begin(), online.end(), [](const Session* a, const Session* b) { return a->station < b->station; });
  for (const Session* x : online)
    if (x->player.name.compare(0, 32, m->name) == 0) {
      if (x->chatChannels[4] || x->chatChannels[5]) t_.send(s.conn, encode(ChatNotFound{1}), Delivery::Reliable);
      else t_.send(s.conn, encode(ChatFound{x->station}), Delivery::Reliable);
      return;
    }
  t_.send(s.conn, encode(ChatNotFound{0}), Delivery::Reliable);
}

// Original 0x16 stores any slot <= 5 / channel. Own (anti-manipulation, A238):
// memories 0..3 only below 1000 (the number input takes 3 digits, FUN_0041d440), memory 4 only 0 or a room the station
// is in (no listening to foreign private chats), memory 5 only its trade room (A242)
void Server::onChatChannel(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatChannel(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat channel");
  // A238 / A242: memory 4 only a private room of the station, memory 5 only its trade room (docked pair)
  const bool trade = tradeRooms_.count(m->channel) != 0;
  const bool ok = m->slot < 4    ? m->channel < 1000
                  : m->slot == 4 ? (m->channel == 0 || (inRoom(m->channel, s.station) && !trade))
                                 : (m->channel == 0 || (inRoom(m->channel, s.station) && trade));
  if (!ok) {
    ++refusedChat_;
    return;
  }
  s.chatChannels[m->slot] = m->channel;
}

// Own (anti-manipulation, A241), the client's rule DAT_00603b64 (FUN_0041f230): the own jammer runs, or a fresh report
// of another SARAC at sea with its jammer is closer than 100000 (FUN_00526660, 3D distance FUN_0054d600, wrapped)
bool Server::chatJammed(const Session& s) const {
  if (!s.hasState) return false;
  if (s.state.flags & SubState::Jammer) return true;
  for (const auto& [id, o] : sessions_) {
    if (&o == &s || !o.loggedIn || !o.hasState || !(o.state.flags & SubState::Jammer)) continue;
    if (lastNowMs_ - o.lastAcceptMs > kJamFreshMs) continue;
    const double dx = wrapDelta(s.state.pos[0], o.state.pos[0]), dy = double(o.state.pos[1]) - s.state.pos[1],
                 dz = wrapDelta(s.state.pos[2], o.state.pos[2]);
    if (std::sqrt(dx * dx + dy * dy + dz * dz) < 100000.0) return true;
  }
  return false;
}

// Original 0x3C stores the client's word. Own (A241): the server takes it
// from its own copy of the inventory - FUN_00416c60, an item of type 0x27 (RADIO_DESCRAMBLER) anywhere in the cargo
bool Server::hasDescrambler(const Session& s) const {
  for (const inv::Item& e : s.items)
    if (const CatalogItem* it = game_.catalog().find(e.id); it && it->keyword == "RADIO_DESCRAMBLER") return true;
  return false;
}

bool Server::inRoom(uint16_t room, uint16_t station) const {
  auto it = rooms_.find(room);
  return it != rooms_.end() && station != 0 &&
         std::find(it->second.begin(), it->second.end(), station) != it->second.end();
}

bool Server::takeInvite(uint16_t from, uint16_t to, uint16_t room, int64_t nowMs) {
  invites_.erase(std::remove_if(invites_.begin(), invites_.end(),
                                [&](const Invite& i) { return nowMs - i.atMs > kInviteMs; }),
                 invites_.end());
  for (auto it = invites_.begin(); it != invites_.end(); ++it)
    if (it->from == from && it->to == to && it->room == room) {
      invites_.erase(it);
      return true;
    }
  return false;
}

Server::Session* Server::sessionAt(uint16_t station) {
  for (auto& [id, x] : sessions_)
    if (x.loggedIn && x.station == station) return &x;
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
void Server::onChatPrivate(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeChatPrivate(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed private chat");
  if (!chatAllowed(s)) return;
  auto send = [&](Session& to, const ChatPrivate& c) { t_.send(to.conn, encode(c), Delivery::Reliable); };
  auto member = [&](Session& to, const Session& who, bool joined) {
    t_.send(to.conn, encode(ChatMember{who.station, uint8_t(joined), who.player.name}), Delivery::Reliable);
  };
  auto add = [](std::array<uint16_t, 8>& r, uint16_t st) {
    for (uint16_t& x : r)
      if (x == 0) { x = st; break; }
  };
  auto refuse = [&] { ++refusedPrivate_; };
  if (m->kind == 1 || m->kind == 4) return refuse();
  if (m->kind == 6 || m->kind == 7) return onTradeRoom(s, *m);
  // A242: a trade room is neither joined, invited to nor left like a private room
  if (m->room != 0 && tradeRooms_.count(m->room)) return refuse();
  if (m->kind == 5) {  // the receiver field carries the leaver's own station (FUN_0041eab0); only the room counts
    if (!inRoom(m->room, s.station)) return refuse();
    leaveRoom(s, m->room);
    return;
  }
  Session* to = sessionAt(m->station);
  if (!to) return send(s, ChatPrivate{m->station, 1, 0, {}});
  if (to == &s) return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) return send(s, ChatPrivate{to->station, 2, 0, {}});
  auto room = rooms_.find(m->room);
  if (m->kind == 2) {  // refusal of an invitation (FUN_0041ebb0 kind 3 -> 2)
    if (!takeInvite(to->station, s.station, m->room, nowMs)) return refuse();
    return send(*to, ChatPrivate{s.station, 2, m->room, {}});
  }
  if (m->kind == 0) {
    if (!takeInvite(to->station, s.station, m->room, nowMs)) return refuse();
    if (m->room != 0 && !inRoom(m->room, to->station)) return refuse();
    if (m->room != 0) {
      if (room == rooms_.end()) return;
      for (uint16_t st : room->second)
        if (Session* x = st ? sessionAt(st) : nullptr) {
          member(*x, s, true);
          member(s, *x, true);
        }
      add(room->second, s.station);
      return send(*to, ChatPrivate{s.station, m->kind, m->room, {}});
    }
    lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
    std::array<uint16_t, 8> r{};
    add(r, s.station);
    add(r, to->station);
    rooms_[uint16_t(lastRoom_)] = r;
    send(s, ChatPrivate{to->station, m->kind, uint16_t(lastRoom_), {}});
    send(*to, ChatPrivate{s.station, m->kind, uint16_t(lastRoom_), {}});
    member(*to, s, true);
    member(s, *to, true);
    return;
  }
  if (m->kind == 3) {
    if (m->room != 0 && !inRoom(m->room, s.station)) return refuse();
    if (chatJammed(s)) return refuse();  // A241: Chat_OpenPrivate FUN_004e4b00 needs DAT_00603b64 == 0
    if (m->room != 0 && room != rooms_.end() &&
        std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }) == kRoomSize)
      return send(s, ChatPrivate{m->station, 4, m->room, {}});  // full: kind 4 back, nothing forwarded
    invites_.push_back({s.station, to->station, m->room, nowMs});  // only invitations that were forwarded count
    return send(*to, ChatPrivate{s.station, 3, m->room, s.player.name});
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
void Server::onTradeRoom(Session& s, const ChatPrivate& m) {
  auto refuse = [&] { ++refusedPrivate_; };
  if (m.kind == 7) {
    if (!tradeRooms_.count(m.room) || !inRoom(m.room, s.station)) return refuse();
    closeTradeRoom(m.room, s.station);
    return;
  }
  Session* to = sessionAt(m.station);
  if (m.room != 0 || !to || to == &s || s.dockedWith != to->station || to->dockedWith != s.station ||
      tradeRoomOf(s.station) || tradeRoomOf(to->station))
    return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) {
    t_.send(s.conn, encode(ChatPrivate{to->station, 2, 0, {}}), Delivery::Reliable);
    return;
  }
  lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
  const uint16_t id = uint16_t(lastRoom_);
  rooms_[id] = {s.station, to->station, 0, 0, 0, 0, 0, 0};
  tradeRooms_.insert(id);
  t_.send(s.conn, encode(ChatPrivate{to->station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatPrivate{s.station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatMember{s.station, 1, s.player.name}), Delivery::Reliable);
  t_.send(s.conn, encode(ChatMember{to->station, 1, to->player.name}), Delivery::Reliable);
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
      for (uint16_t o : members)
        if (!from && o && o != st) from = o;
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
void Server::onTrade(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTrade(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed trade");
  auto refuse = [&] { ++refusedTrade_; };
  std::erase_if(trades_, [&](const PendingTrade& t) { return nowMs - t.ms > kTradeAnswerMs; });
  Session* to = sessionAt(m->station);
  if (!to || to == &s || s.dockedWith != to->station || to->dockedWith != s.station) return refuse();
  Trade out = *m;
  out.station = s.station;
  auto forward = [&] { t_.send(to->conn, encode(out), Delivery::Reliable); };
  switch (m->kind) {
    case 0:    // offer item
    case 3: {  // give item
      const inv::Item want{m->item.bay, m->item.id, m->item.state, m->item.fill, m->item.ammo, m->item.damage,
                           m->item.upgrades, m->item.packed};
      auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) { return e == want; });
      if (it == s.items.end())  // any bay: the client may have moved it since its last cargo report
        it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
          return e.id == want.id && e.fill == want.fill && e.ammo == want.ammo && e.damage == want.damage &&
                 e.upgrades == want.upgrades && e.packed == want.packed;
        });
      if (it == s.items.end()) return refuse();
      if (m->kind == 3) {
        if (std::any_of(trades_.begin(), trades_.end(), [&](const PendingTrade& t) { return t.from == s.station; }))
          return refuse();
        trades_.push_back({s.station, to->station, false, 0, *it, nowMs});
      }
      out.amount = 0;
      out.item = toCargo(0, 0, {*it}).items[0];
      return forward();
    }
    case 1:    // offer credits
    case 4:    // give credits
      if (m->amount <= 0 || m->amount > s.player.account) return refuse();
      if (m->kind == 4) {
        if (std::any_of(trades_.begin(), trades_.end(), [&](const PendingTrade& t) { return t.from == s.station; }))
          return refuse();
        trades_.push_back({s.station, to->station, true, m->amount, {}, nowMs});
      }
      out.item = {};
      return forward();
    case 2:
      out.amount = 0;
      out.item = {};
      return forward();
    default: {  // 5: answer of the receiver
      auto p = std::find_if(trades_.begin(), trades_.end(),
                            [&](const PendingTrade& t) { return t.from == to->station && t.to == s.station; });
      const bool item = m->answer == 1, credits = m->answer == 4, no = m->answer == 2 || m->answer == 8;
      if (p == trades_.end() || (!item && !credits && !no) || (item && p->credits) || (credits && !p->credits))
        return refuse();
      if (item) {
        auto it = std::find(to->items.begin(), to->items.end(), p->item);
        if (it != to->items.end()) to->items.erase(it);
        grant(s, p->item);  // handed out by the server
        saveCargo(*to);
      } else if (credits) {
        to->player.account -= p->amount;
        s.player.account += p->amount;
        saveCargo(*to);
        saveCargo(s);
      }
      trades_.erase(p);
      out.amount = 0;
      out.item = {};
      ++tradesDone_;
      return forward();
    }
  }
}

// kind 5 / the original server: the station leaves; one member left -> he gets kind 5 (and leaves as well,
// FUN_0041ebb0) plus 0xB2; none -> the room is deleted; more -> 0xB2 to each
void Server::leaveRoom(Session& s, uint16_t roomId) {
  auto room = rooms_.find(roomId);
  if (room == rooms_.end()) return;
  for (uint16_t& x : room->second)
    if (x == s.station) { x = 0; break; }
  if (s.chatChannels[4] == roomId) s.chatChannels[4] = 0;  // own (A238): no more listening after leaving
  std::vector<Session*> rest;
  for (uint16_t st : room->second)
    if (Session* x = st ? sessionAt(st) : nullptr) rest.push_back(x);
  const int count = int(std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }));
  const auto left = encode(ChatMember{s.station, 0, s.player.name});
  if (count == 0) {
    rooms_.erase(room);
    return;
  }
  if (count == 1) {
    for (Session* x : rest) {
      t_.send(x->conn, encode(ChatPrivate{s.station, 5, roomId, {}}), Delivery::Reliable);
      t_.send(x->conn, left, Delivery::Reliable);
    }
    return;
  }
  for (Session* x : rest) t_.send(x->conn, left, Delivery::Reliable);
}

}  // namespace sarac::server
