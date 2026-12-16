#pragma once
// "Melde Spieler an SysOp" (CHAT_R_S.DLG / CHAT_R_C.DLG, React5.cpp FUN_004e5980): report a player's radio messages to
// the operator. Logic without the front end; shared by the client (dialog) and the selftest.
#include <optional>
#include <string>
#include <vector>

namespace sarac {

class Radio;

class PlayerReport {
 public:
  // DAT_00643314 (FUN_004e5530): one entry per message of the channel, " %s : %s" (sender, text) or " %s" without a
  // sender name; the first character is '>' while the entry is marked (messages of the reported player at the start)
  struct Entry { std::string text; int senderId = -1; };
  struct Out { int station = 0; std::string about, subject; std::vector<std::string> lines; };

  // FUN_004e5fa0 / FUN_004e5980 event 0xD: station = DAT_00603738 (menu line 3, FUN_004e8580 0x4e86fc); the channel is
  // the private room (DAT_00603724) or the current memory; header (widget 10) "%s %d \"%s\"" below 1000 else
  // "%s \"%s\"" with text 33 "Kanal"; ownName = Player +0x3A0 for the own messages (person id 0)
  void open(const Radio& radio, int station, const std::string& ownName, const std::string& kanal);
  const std::string& header() const { return header_; }
  int station() const { return station_; }
  const std::string& about() const { return about_; }
  const std::vector<Entry>& entries() const { return entries_; }
  // list box 1: only the reported player's entries (index into entries(), item data 0x80000000 + index)
  const std::vector<int>& rows() const { return rows_; }
  std::string rowText(int row) const;  // entry text without the marker (FUN_00503510 on text + 1)
  bool marked(int row) const;
  // FUN_004e56d0: the marker flips ('>' <-> ' ', list colour (200,0,0) / (0,200,0))
  void toggle(int row);
  // FUN_004e5810: nothing marked -> nullopt. Else the lines: the header (leading blanks skipped, more than one
  // character left), then for every marked entry the window index-5..index+5 of all entries, windows not repeated;
  // marked entries keep '>', the others lose the leading blank. subject = EDIT 53 (0x93 FUN_004ad920)
  std::optional<Out> build(const std::string& subject) const;

  static constexpr int kContext = 5;
  static constexpr size_t kMaxSubject = 64;  // EDIT 53 length byte, 0x93 strncpy 0x40, server strncpy 0x41
  static constexpr size_t kMaxLines = 400;   // own (A239): protocol limit, server check
  static constexpr size_t kMaxLine = 300;    // own (A239): name 32 + " : " + text 255

 private:
  int station_ = 0;
  std::string about_, header_;
  std::vector<Entry> entries_;
  std::vector<int> rows_;
};

}  // namespace sarac
