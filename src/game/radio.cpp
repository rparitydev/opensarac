#include "game/radio.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace sarac {

namespace {
// DAT_005aae90: 23 pairs (frequency, text id) up to 0x5aaeec; 783 is named after the fifth city (city +0x120), 990..993
// "<city> Nachrichten" (195) and 994..997 "<city> Stadt" (107) as "%s %s" (0x5aaefc)
struct Fixed { int freq, text; };
constexpr Fixed kTable[] = {{0, 166},  {1, 5},     {2, 6},     {3, 275},   {9, 7},     {12, 8},
                            {20, 9},   {21, 10},   {22, 11},   {23, 12},   {68, 657},  {500, 13},
                            {501, 13}, {502, 13},  {783, 107}, {990, 195}, {991, 195}, {992, 195},
                            {993, 195}, {994, 107}, {995, 107}, {996, 107}, {997, 107}};
constexpr int kPublic = 20;    // "Öffentlicher Chat"
constexpr int kPirate = 783;   // 0x30F
constexpr int kNews0 = 990;    // 0x3DE..0x3E1 city news (system messages, kept)
constexpr int kCity0 = 994;    // 0x3E2..0x3E5 city channels
constexpr int64_t kKeepMs = 300000;  // FUN_0041ca70: 300 s (FUN_0045adf0 seconds)
}  // namespace

void Radio::init(Mode mode, int ownCity, const std::function<std::string(int)>& text,
                 const std::array<std::string, 5>& cityNames) {
  mode_ = mode;
  ownCity_ = ownCity;
  channels_.clear();
  privateName_ = text(28);
  for (const Fixed& f : kTable) {
    Channel c{f.freq, text(f.text)};
    if (f.freq == kPirate) c.name = cityNames[4];
    else if (f.freq >= kNews0 && f.freq < kNews0 + 8) {
      const int city = f.freq < kCity0 ? f.freq - kNews0 : f.freq - kCity0;
      c.name = cityNames[size_t(city)] + " " + text(f.text);
    }
    channels_.push_back(std::move(c));
  }
  table_ = channels_;
  // FUN_0041b7a0 (asm 0x41bb2b..0x41bb98): slots = list entries 0, 0, 6 (20), 0; current slot 2, free for all 1
  slots_ = {0, 0, kPublic, 0};
  current_ = mode == Mode::FreeForAll ? 1 : 2;
  private_ = 0;
  // game start: Game_StartMode FUN_00475350 (asm 0x475628) slots 1..3 = 20; team combat after SEL_CITY
  // (FUN_00476db0, asm 0x476e9b): 1 = 20, 2 and 3 = 0x3E1 + team; full game with a city (asm 0x476e38): 1 = 0x3E1 +
  // city, 3 = 0x3DD + city (news)
  slots_[1] = slots_[2] = slots_[3] = kPublic;
  if (mode == Mode::TeamCombat && ownCity >= 1 && ownCity <= 4) slots_[2] = slots_[3] = 0x3E1 + ownCity;
  if (mode == Mode::Full && ownCity >= 1 && ownCity <= 4) {
    slots_[1] = 0x3E1 + ownCity;
    slots_[3] = 0x3DD + ownCity;
  }
  typing_ = number_ = false;
  input_.clear();
  log_.clear();
  persons_.clear();
  // FUN_0041bf70 / FUN_0041c100 at the end of Radio_Init (all modes but AOL DAT_0063971c == 5, not rebuilt)
  if (!store_.empty()) setStore(store_);
  if (!personStore_.empty()) setPersonStore(personStore_);
}

const Radio::Channel* Radio::channel(int freq) const {
  for (const Channel& c : channels_)
    if (c.freq == freq) return &c;
  return nullptr;
}

Radio::Channel& Radio::findOrAdd(int freq, bool listed) {
  auto it = channels_.begin();
  for (; it != channels_.end() && it->freq < freq; ++it) {}
  if (it != channels_.end() && it->freq == freq) return *it;
  Channel c{freq, {}, listed};
  bool inTable = false;
  for (const Channel& t : table_)
    if (t.freq == freq) { c.name = t.name; inTable = true; }
  if (!inTable) c.name = freq > 1000 ? privateName_ : std::to_string(freq);  // asm 0x41c200: "%i" up to 1000
  return *channels_.insert(it, std::move(c));
}

bool Radio::enterPrivate(int room) {
  cancel();  // FUN_0041fb20
  if (private_ == room) return false;
  if (private_) leavePrivate();
  findOrAdd(room, false);
  private_ = room;
  return true;
}

void Radio::enterTrade(int room) {
  findOrAdd(room, false);
  trade_ = room;
}

int Radio::leaveTrade() {
  if (!trade_) return 0;
  const int room = trade_;
  trade_ = 0;
  for (Channel& c : channels_)
    if (c.freq == room) c.listed = false;  // +0xC = 0
  if (room != private_ && std::find(slots_.begin(), slots_.end(), room) == slots_.end()) drop(room);
  return room;
}

int Radio::leavePrivate() {
  if (!private_) return 0;
  cancel();
  for (Person& p : persons_) p.busy = false;
  const int room = private_;
  private_ = 0;
  for (Channel& c : channels_)
    if (c.freq == room) c.listed = false;  // +0xC = 0
  if (std::find(slots_.begin(), slots_.end(), room) == slots_.end()) drop(room);
  return room;
}

void Radio::setPersonBusy(int id, bool busy) {
  for (Person& p : persons_)
    if (p.id == id) p.busy = busy;
}

void Radio::drop(int freq) {  // FUN_0041c2f0: messages go; an unbooked channel goes as well
  log_.erase(std::remove_if(log_.begin(), log_.end(), [&](const Message& m) { return m.channel == freq; }), log_.end());
  channels_.erase(std::remove_if(channels_.begin(), channels_.end(),
                                 [&](const Channel& c) { return c.freq == freq && !c.listed; }),
                  channels_.end());
}

bool Radio::book() {
  const int f = currentChannel();
  if (f >= 1000) return false;
  Channel& c = findOrAdd(f, true);
  if (c.listed) return false;
  c.listed = true;
  save();
  return true;
}

void Radio::strike(int freq) {
  for (Channel& c : channels_)
    if (c.freq == freq) c.listed = false;
  if (slots_[1] != freq && slots_[2] != freq && slots_[3] != freq) drop(freq);  // memories 1..3 (0x603718..)
  save();
}

std::vector<int> Radio::bookedOwn() const {
  std::vector<int> r;
  for (const Channel& c : channels_) {
    bool inTable = false;
    for (const Channel& t : table_) inTable = inTable || t.freq == c.freq;
    if (c.listed && !inTable) r.push_back(c.freq);  // FUN_0041c090: FUN_0041b770 == 0 and +0xC
  }
  return r;
}

void Radio::setStore(const std::filesystem::path& file) {
  store_ = file;
  std::ifstream in(file, std::ios::binary);
  uint8_t b[2];
  while (in.read(reinterpret_cast<char*>(b), 2)) findOrAdd(b[0] | b[1] << 8, true).listed = true;
}

void Radio::save() const {
  if (store_.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(store_.parent_path(), ec);
  std::ofstream out(store_, std::ios::binary | std::ios::trunc);
  for (int f : bookedOwn()) {
    const char b[2] = {char(f & 0xFF), char((f >> 8) & 0xFF)};
    out.write(b, 2);
  }
}

bool Radio::setSlot(int slot, int freq) {
  if (slot < 0 || slot >= 4 || slots_[size_t(slot)] == freq) return false;
  typing_ = number_ = false;  // FUN_0041fb20
  input_.clear();
  const int old = slots_[size_t(slot)];
  if (std::count(slots_.begin(), slots_.end(), old) < 2) drop(old);  // asm 0x41c3c0: fewer than two holders
  findOrAdd(freq, false);
  slots_[size_t(slot)] = freq;
  if (freq > 0x3DD && freq < 0x3E2) fillNews(freq);  // 0x41c3fd
  return true;
}

void Radio::changeHome(int city) {
  ownCity_ = city;
  for (size_t i = 1; i <= 3; ++i) {
    if (slots_[i] >= 0x3E2 && slots_[i] < 0x3E6) setSlot(int(i), city <= 4 ? 0x3E1 + city : 0x30F);
    if (city != 0 && slots_[i] >= 0x3DE && slots_[i] < 0x3E2) setSlot(int(i), 0x3DD + city);  // re-read (asm 0x41f86e)
  }
}

void Radio::fillNews(int channel) {
  if (channel < kNews0 || channel >= kCity0) return;
  log_.erase(std::remove_if(log_.begin(), log_.end(), [&](const Message& m) { return m.channel == channel; }),
             log_.end());
  if (!newsSource_) return;
  const News n = newsSource_(channel - 0x3DD);
  for (const std::string& l : n.lines) addMessage(channel, Sender::System, {}, l, lastNowMs_);
  newsAttackMs_ = std::max(newsAttackMs_, n.newestAttackMs);
}

void Radio::refreshNews() {
  // **approximation** A240: the branch for a player without a city and memory 0 (FUN_0041f9f0 0x41f9f0) is left out
  for (size_t i = 0; i < slots_.size(); ++i) {
    const int f = slots_[i];
    if (f < kNews0 || f >= kCity0) continue;
    if (std::find(slots_.begin(), slots_.begin() + long(i), f) != slots_.begin() + long(i)) continue;  // once
    fillNews(f);
  }
}

std::string Radio::channelName(int freq) const {
  for (const Channel& c : channels_)
    if (c.freq == freq) return c.name;
  return {};
}

std::string Radio::header() const {
  char b[300];
  const int f = currentChannel();
  if (f < 1000) std::snprintf(b, sizeof b, "%-3i \"%s\"", f, channelName(f).c_str());
  else std::snprintf(b, sizeof b, "\"%s\"", channelName(f).c_str());
  return b;
}

void Radio::cycle() {
  typing_ = number_ = false;
  input_.clear();
  if (mode_ == Mode::FreeForAll) current_ = current_ == 0 ? 1 : 0;
  else current_ = current_ == 3 ? 0 : current_ + 1;
}

bool Radio::keyTaken(int dik, bool down) {
  if (!down) return false;
  if (dik == 1) return true;  // Esc
  // FUN_0048e6f0: DAT_005c3b04[dik] for 0..0x7F (the character keys of the main block)
  return (dik >= 0x02 && dik <= 0x1C) || (dik >= 0x1E && dik <= 0x29) || (dik >= 0x2B && dik <= 0x35) || dik == 0x39;
}

bool Radio::maySend(int ch, int ownCity) {
  if (ch == 0) return false;
  const bool cityOk = ch < kNews0 || ch > kCity0 + 3 || (ch == 0x3E1 + ownCity && ownCity != 0);
  return cityOk && !(ch == kPirate && ownCity <= 4);
}

bool Radio::reaches(int ch, int senderCity, int receiverCity, bool receiverKnowsSender, bool descrambler) {
  if ((ch >= kNews0 && ch <= kNews0 + 9) || ch == kPirate) {
    if (senderCity != 0 && senderCity == receiverCity) return true;
    return descrambler;
  }
  if (ch == 1) return receiverKnowsSender;
  return true;
}

int Radio::beginInput(bool jammed) {
  const int ch = currentChannel();
  if (ch == 0) return 279;            // "Auf diesem Kanal können keine Mitteilungen versandt werden"
  if (jammed && ch != 3) return -1;   // jammed: Enter does nothing (only "Satellit" works)
  if (!maySend(ch, ownCity_)) return 279;
  typing_ = true;  // DAT_005aaeec = 6
  input_.clear();
  return 0;
}

int Radio::beginNumber() {
  if (private_) return -1;  // asm 0x41ce4e: nothing during a private chat
  if (current_ == 0) return 276;
  typing_ = false;
  number_ = true;  // DAT_005aaeec = 4, buffer DAT_00603b48 cleared
  input_.clear();
  return 0;
}

void Radio::typeChar(unsigned char c) {
  if (number_) {
    if (c >= '0' && c <= '9' && input_.size() < 3) input_ += char(c);
    return;
  }
  if (typing_ && c >= 0x20 && input_.size() < 0xFF) input_ += char(c);
}

void Radio::backspace() {
  if (typing() && !input_.empty()) input_.pop_back();
}

void Radio::cancel() {
  typing_ = number_ = false;
  input_.clear();
}

std::optional<std::string> Radio::commit() {
  if (number_) {  // 0x41d466: atoi > 0 or exactly "0" -> Radio_SetSlot(current memory, number)
    const std::string s = input_;
    number_ = false;
    input_.clear();
    if (!s.empty() && (std::atoi(s.c_str()) > 0 || s == "0")) setSlot(current_, std::atoi(s.c_str()));
    return std::nullopt;
  }
  if (!typing_) return std::nullopt;
  typing_ = false;
  const size_t first = input_.find_first_not_of(' ');
  std::string s = first == std::string::npos ? std::string() : input_.substr(first);
  input_.clear();
  if (s.empty()) return std::nullopt;
  return s;
}

bool Radio::addMessage(int channel, Sender kind, const std::string& sender, const std::string& text, int64_t nowMs,
                       int senderId) {
  if (channel >= kNews0 && channel < kCity0) { kind = Sender::System; senderId = -1; }  // 0x3DE..0x3E1: 0xFFFE
  if (senderId >= 0 && trade_ == 0)  // FUN_0041c740: blocked senders count only outside a trade room (DAT_00603728)
    if (const Person* p = person(senderId); p && (p->flags & 2)) return false;
  if (!held(channel) && std::find(slots_.begin(), slots_.end(), channel) == slots_.end()) return false;
  if (senderId >= 0) findOrAddPerson(senderId);  // FUN_0041c620
  log_.push_back({channel, kind, sender, text, nowMs, senderId});
  return true;
}

const Radio::Person* Radio::person(int id) const {
  for (const Person& p : persons_)
    if (p.id == id) return &p;
  return nullptr;
}

Radio::Person& Radio::findOrAddPerson(int id) {
  for (Person& p : persons_)
    if (p.id == id) return p;
  persons_.push_back(Person{id, {}, 0, 0, false, false, 0});  // FUN_004256b0: appended, name empty until the info
  return persons_.back();
}

void Radio::setPersonInfo(int id, const std::string& name, int city, int rank) {
  auto it = std::find_if(persons_.begin(), persons_.end(), [&](const Person& p) { return p.id == id; });
  if (it == persons_.end()) return;  // only persons the radio knows (asked for by 0x10)
  Person p = *it;
  persons_.erase(it);
  p.name = name.substr(0, 0x1F);
  p.city = city;
  p.rank = rank;
  // a saved person of that name (+0x34 != 0) takes the station over and keeps its flags (asm 0x41c4c0)
  for (Person& s : persons_)
    if (s.saved && s.name == p.name) {
      s.saved = false;
      s.id = id;
      s.city = city;
      s.rank = rank;
      return;
    }
  auto pos = persons_.begin();  // sorted insert by name (strncmp)
  for (auto i = persons_.begin(); i != persons_.end(); ++i)
    if (i->name.compare(p.name) < 0) pos = i + 1;
  persons_.insert(pos, std::move(p));
}

void Radio::toggleFriend(int id) {
  for (Person& p : persons_)
    if (p.id == id) p.flags ^= 1;
  savePersons();
}

void Radio::toggleBlocked(int id) {
  for (Person& p : persons_)
    if (p.id == id) p.flags ^= 2;
  savePersons();
}

bool Radio::removePerson(int id) {
  if (id == 0 || id == 0xFFFE) return false;  // (and not in the AOL mode 5)
  auto it = std::find_if(persons_.begin(), persons_.end(), [&](const Person& p) { return p.id == id; });
  if (it == persons_.end() || it->flags) return false;
  for (const Message& m : log_)
    if (m.senderId == id) return false;
  persons_.erase(it);
  return true;
}

bool Radio::hasMessage(int id) const {
  for (const Message& m : log_)
    if (m.senderId == id && (held(m.channel) || std::find(slots_.begin(), slots_.end(), m.channel) != slots_.end()))
      return true;
  return false;
}

Radio::Sender Radio::kindOf(const Message& m) const {
  if (m.senderId >= 0)
    if (const Person* p = person(m.senderId)) return (p->flags & 1) ? Sender::Friend : Sender::Other;
  return m.kind;
}

// record of chatmpl.dat = the object (0x40 bytes): +0xC id, +0x10 name[0x20], +0x30 0, +0x31 rank, +0x32 city,
// +0x34 / +0x38 ints, +0x3C flags; load: id 0xFFFD, +0x34 = 1
void Radio::setPersonStore(const std::filesystem::path& file) {
  personStore_ = file;
  std::ifstream in(file, std::ios::binary);
  uint8_t b[0x40];
  while (in.read(reinterpret_cast<char*>(b), sizeof b)) {
    Person p;
    p.id = kSavedId;
    p.name.assign(reinterpret_cast<const char*>(b + 0x10), strnlen(reinterpret_cast<const char*>(b + 0x10), 0x20));
    p.rank = b[0x31];
    p.city = b[0x32];
    p.saved = true;
    p.flags = b[0x3C];
    bool known = false;
    for (const Person& q : persons_) known = known || (q.name == p.name && !p.name.empty());
    if (!known) persons_.push_back(std::move(p));  // FUN_00425630
  }
}

void Radio::savePersons() const {
  if (personStore_.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(personStore_.parent_path(), ec);
  std::ofstream out(personStore_, std::ios::binary | std::ios::trunc);
  for (const Person& p : persons_) {
    if (!p.flags) continue;
    uint8_t b[0x40] = {};
    b[0xC] = uint8_t(p.id);
    b[0xD] = uint8_t(p.id >> 8);
    std::memcpy(b + 0x10, p.name.data(), std::min<size_t>(p.name.size(), 0x1F));
    b[0x31] = uint8_t(p.rank);
    b[0x32] = uint8_t(p.city);
    b[0x34] = p.saved;
    b[0x38] = p.busy;
    b[0x3C] = p.flags;
    out.write(reinterpret_cast<const char*>(b), sizeof b);
  }
}

void Radio::expire(int64_t nowMs) {
  lastNowMs_ = nowMs;
  log_.erase(std::remove_if(log_.begin(), log_.end(),
                            [&](const Message& m) {
                              return !(m.channel >= kNews0 && m.channel < kCity0) && nowMs - m.atMs > kKeepMs;
                            }),
             log_.end());
  // 0x41cb3a: a memory with a news channel, DAT_00603b70 set and older than 120000 ms -> 0, FUN_0041f9f0 (not AOL 5)
  bool news = false;
  for (int f : slots_) news = news || (f >= kNews0 && f < kCity0);
  if (news && newsAttackMs_ != 0 && nowMs - newsAttackMs_ > 120000) {
    newsAttackMs_ = 0;
    refreshNews();
  }
}

std::vector<const Radio::Message*> Radio::messagesOf(int channel) const {
  std::vector<const Message*> r;
  for (const Message& m : log_)
    if (m.channel == channel) r.push_back(&m);
  return r;
}

bool Radio::scrambled(int channel, bool descrambler) const {
  if (descrambler) return false;  // DAT_00603b68
  if (channel >= kNews0 && channel <= kCity0 + 3) {
    int idx = channel - kNews0;
    if (idx > 3) idx = channel - kCity0;
    return idx + 1 != ownCity_;
  }
  return channel == kPirate && ownCity_ < 5;
}

}  // namespace sarac
