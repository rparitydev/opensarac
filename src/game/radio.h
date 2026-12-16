// Radio (Funk) of the SARAC: channels, the four channel memories, messages and the message input of the Socrates
// display mode 3 (Cabina/radio module 0x41b7a0..0x420120, docs/gameplay/24_multiplayer.md).
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace sarac {

class Radio {
 public:
  enum class Mode { Full, TeamCombat, FreeForAll };
  // sender colour classes of FUN_0041da70 (asm 0x41def0): player flag +0x3C bit 1 (friend) (0,200,200); id 0 = own
  // entry "Du" (200,0,0); id 0xFFFE = system / city news (0,200,0); others (200,200,200)
  enum class Sender { Own, Friend, System, Other };
  // channel object (0x1C bytes): +0xC "gebucht" (in the channel list "Kanäle"; table channels always), +0x10 frequency,
  // +0x14 name
  struct Channel { int freq = 0; std::string name; bool listed = true; };
  // senderId: the person (station) of the message, -1 none; the colour class follows his flags when drawn
  struct Message { int channel = 0; Sender kind = Sender::Other; std::string sender, text; int64_t atMs = 0;
                   int senderId = -1; };
  // person of the player list DAT_0060372c (0x40 bytes): +0xC id (station; 0 "Du", 0xFFFE own name, 0xFFFD saved and
  // not online), +0x10 name (0x20), +0x31 rank, +0x32 city (0 none, 1..5), +0x34 saved (from chatmpl.dat, not yet
  // matched), +0x38 in a private chat, +0x3C flags (bit 0 friend, bit 1 blocked)
  static constexpr int kSavedId = 0xFFFD;
  struct Person { int id = 0; std::string name; int rank = 0, city = 0; bool saved = false, busy = false; uint8_t flags = 0; };

  // Radio_Init FUN_0041b7a0 + slot set-up of the game start: text(id) = TEXTS.GX$, cityNames = the five cities
  // (city +0x120; index 4 = DAT_00639710 for channel 783). ownCity = Player +0x3C1 (1..4 main cities, 5 pirates, 0 none)
  void init(Mode mode, int ownCity, const std::function<std::string(int)>& text,
            const std::array<std::string, 5>& cityNames);

  const std::vector<Channel>& channels() const { return channels_; }
  // DAT_00603714..: memories 0..3, 4 = the private chat room (DAT_00603724, server station +0x214), 5 = the trade room of
  // a docked pair (DAT_00603728, +0x218)
  int slotChannel(int slot) const {
    return slot >= 0 && slot < 4 ? slots_[size_t(slot)] : slot == 4 ? private_ : slot == 5 ? trade_ : 0;
  }
  int currentSlot() const { return current_; }  // DAT_00603b4c
  // everywhere (display, input, send, radio screen): the private chat if there is one, else the current memory
  int currentChannel() const { return private_ ? private_ : slots_[size_t(current_)]; }
  int privateChannel() const { return private_; }
  // FUN_0041e9a0: ends an input, leaves another private chat (local part of FUN_0041eab0), the room becomes an unbooked
  // channel ("privat", FUN_0041c160) and the current one; false if it is the room already
  bool enterPrivate(int room);
  // FUN_0041eab0 (local part): ends an input, every person +0x38 = 0, room channel unbooked and dropped; returns the
  // room left (0: none)
  int leavePrivate();
  // FUN_0041ebb0 case 6 (room != 0): DAT_00603728 = FUN_0041c160(room, 0) (unbooked channel "privat"), memory 5
  void enterTrade(int room);
  // case 7: memory 5 = 0, channel +0xC = 0 and dropped (FUN_0041c2f0) unless another memory holds it; returns the room
  int leaveTrade();
  int tradeChannel() const { return trade_; }
  void setPersonBusy(int id, bool busy);  // 0xB1 / 0xB2 (FUN_004a9230 / FUN_004a92a0): +0x38
  void setCurrent(int slot) { if (slot >= 0 && slot < 4) current_ = slot; }  // radio screen 81..84 (FUN_004e8ad0 0x1A)
  // Radio_SetSlot FUN_0041c390: put a channel into a memory slot (0..3); returns true when it changed (online: 0x16 to
  // the server). The old channel is dropped (FUN_0041c2f0) when no other memory holds it, the new one is looked up or
  // created unbooked (Radio_FindOrAddChannel FUN_0041c160)
  bool setSlot(int slot, int freq);
  const Channel* channel(int freq) const;
  // FUN_0041c160: name of the table entry, else "%i" (up to 1000) or text 28 "privat"; sorted by frequency
  Channel& findOrAdd(int freq, bool listed);
  // Chat_Handler 0x1D 0x2C "Buche Kanal": the current channel (below 1000) goes into the list; true if it changed
  bool book();
  // FUN_004e8580 "Streiche Kanal": out of the list, dropped when memory 1..3 do not hold it
  void strike(int freq);
  // FUN_004e8580 "Definiere als Kanal 1..3": memory 1..3 gets the channel
  // chatchn.dat (Radio_LoadChannels FUN_0041c100 / Radio_SaveChannels FUN_0041c090): u16 frequencies of the booked
  // channels that are not in the table; loaded by init (every mode but AOL 5), written on every change
  void setStore(const std::filesystem::path& file);
  std::vector<int> bookedOwn() const;

  // player list
  const std::vector<Person>& persons() const { return persons_; }
  const Person* person(int id) const;
  Person& findOrAddPerson(int id);  // FUN_0041c620 (online: 0x10 asks the server for the info)
  // FUN_0041c440 (player info 0x11 with bit 1): name, city, rank; sorted by name; a saved person of that name takes the
  // station over (its flags stay, the messages move to it)
  void setPersonInfo(int id, const std::string& name, int city, int rank);
  void toggleFriend(int id);   // FUN_004e8580 line 0: +0x3C ^= 1
  void toggleBlocked(int id);  // line 1: +0x3C ^= 2
  // line 4 FUN_0041c6e0: not "Du"/own, no flags and no message of his in any channel -> removed
  bool removePerson(int id);
  bool hasMessage(int id) const;  // a message of the person in a channel of the memories (FUN_004e6160 colour)
  Sender kindOf(const Message& m) const;
  // chatmpl.dat (FUN_0041bf70 / FUN_0041bf10): the 0x40-byte records of the persons with flags; loaded as 0xFFFD saved
  void setPersonStore(const std::filesystem::path& file);
  std::string channelName(int freq) const;
  // header of the display: "%-3i \"%s\"" below 1000, else "\"%s\"" (0x5ab014 / 0x5ab020)
  std::string header() const;

  // FUN_0041cc80: may this player send on the channel at all? (channel 0, city news 990..993, a foreign city channel
  // 994..997, 783 without being a pirate: no) - shared by the client and the server (anti-manipulation)
  static bool maySend(int channel, int ownCity);
  // key filter of the radio input FUN_0041cec0 (DAT_0063dc18, called by FUN_0048f2b0 with ECX = DIK scan code, EDX =
  // key down): a pressed Esc or a key of the table DAT_005c3b04 (0x02..0x1C, 0x1E..0x29, 0x2B..0x35, 0x39) is taken;
  // releases and all other keys (Ctrl, Shift, Alt, F keys, keypad, arrows) still reach the game
  static bool keyTaken(int dik, bool down);
  // the original server: does a receiver get it? (subscribed is checked by the caller) channel 1 only if
  // the receiver knows the sender; city channels 990..999 and 783 for the same home city, else only with descrambler
  static bool reaches(int channel, int senderCity, int receiverCity, bool receiverKnowsSender, bool receiverDescrambler);
  // Shift+R FUN_0041cc10: free for all toggles slots 0/1, the other modes cycle 0..3; ends an input (FUN_0041fb20)
  void cycle();
  // Enter FUN_0041cc80: 0 = input started, otherwise the text id of the 3-s message (279: channel 0, news channels
  // 990..993, foreign city channels, 783 for non-pirates). jammed: own SARAC jammed -> nothing happens (-1)
  int beginInput(bool jammed);
  bool typing() const { return typing_ || number_; }  // any radio input takes the keys
  bool textInput() const { return typing_; }            // DAT_005aaeec = 6 (Enter)
  bool numberInput() const { return number_; }          // DAT_005aaeec = 4 (R)
  // R FUN_0045fd70 -> FUN_0041ce30: memory 0 -> text 276 "Kanal 0 kann nicht geändert werden", else the number input
  // (callback 0x41d440: digits up to 3, 8 deletes, 0x0D sets the memory when the number is > 0 or "0", 0x1B cancels)
  int beginNumber();
  const std::string& input() const { return input_; }
  void typeChar(unsigned char c);  // FUN_0041cef0: 0x20..0xFF while shorter than 255; number input: '0'..'9' up to 3
  void backspace();
  void cancel();                   // 0x1B
  // 0x0D: leading blanks dropped; non-empty -> the message to send on the current channel (channel 3 "Satellit" needs
  // 5 energy units, checked by the caller); the input ends either way. Number input: sets the memory, no message
  std::optional<std::string> commit();

  // Chat_AddMessage FUN_0041c740: kept only when a memory slot holds the channel; city news 990..993 count as system
  // A blocked sender (+0x3C bit 1) is dropped (FUN_0041c740, not while in a trade room DAT_00603728).
  bool addMessage(int channel, Sender kind, const std::string& sender, const std::string& text, int64_t nowMs,
                  int senderId = -1);
  // FUN_0041ca70: older than 300 s, except the news channels 990..993; those are rebuilt (FUN_0041f9f0) 120 s after the
  // newest attack they show (DAT_00603b70)
  void expire(int64_t nowMs);
  // city news (Radio_FillNews FUN_0041f8a0): source(city 1..4) -> lines + newest attack time; filled when a memory gets
  // 990..993 (Radio_SetSlot 0x41c3fd) and by refreshNews
  struct News { std::vector<std::string> lines; int64_t newestAttackMs = 0; };
  void setNewsSource(std::function<News(int city)> f) { newsSource_ = std::move(f); }
  void fillNews(int channel);
  // FUN_0041f9f0: every news channel 990..993 of the memories once (called by the network receivers in the original)
  void refreshNews();
  std::vector<const Message*> messagesOf(int channel) const;
  // FUN_0041da70: foreign city channel (990..997 of another city) or 783 without being a pirate, and no descrambler
  bool scrambled(int channel, bool descrambler) const;
  int ownCity() const { return ownCity_; }
  void setOwnCity(int city) { ownCity_ = city; }  // Player +0x3C1 read by the send rules (expulsion FUN_004bfd10)
  // Player_JoinCity FUN_004bff00 -> FUN_0041f830 (asm 0x41f830..0x41f89e): +0x3C1 = city; memories 1..3 holding a city
  // channel 0x3E2..0x3E5 get 0x3E1 + city (above 4: 0x30F), then (city != 0) memories holding news 0x3DE..0x3E1 get
  // 0x3DD + city (Radio_SetSlot each: the old channel dropped when no other memory holds it, the new news filled);
  // everything else (other channels, their messages, the current memory) stays
  void changeHome(int city);

 private:
  Mode mode_ = Mode::Full;
  int ownCity_ = 0;
  std::vector<Channel> channels_;
  std::array<int, 4> slots_{};
  int current_ = 2;
  int private_ = 0;  // DAT_00603724 (frequency of the room channel)
  int trade_ = 0;    // DAT_00603728 (frequency of the trade room channel)
  bool held(int channel) const { return channel != 0 && (channel == private_ || channel == trade_ ||
                                         std::find(slots_.begin(), slots_.end(), channel) != slots_.end()); }
  bool typing_ = false, number_ = false;
  std::function<News(int)> newsSource_;
  int64_t newsAttackMs_ = 0;  // DAT_00603b70
  int64_t lastNowMs_ = 0;     // clock of the last expire (message time of the news)
  std::string privateName_;                          // text 28
  std::vector<Channel> table_;                       // DAT_005aae90 with the names
  std::filesystem::path store_, personStore_;
  std::vector<Person> persons_;
  void savePersons() const;
  void drop(int freq);                               // FUN_0041c2f0
  void save() const;
  std::string input_;
  std::vector<Message> log_;
};

}  // namespace sarac
