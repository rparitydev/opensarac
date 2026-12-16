#include "game/report.h"

#include <algorithm>
#include <cstdio>

#include "game/radio.h"

namespace sarac {

void PlayerReport::open(const Radio& radio, int station, const std::string& ownName, const std::string& kanal) {
  station_ = station;
  entries_.clear();
  rows_.clear();
  const int ch = radio.currentChannel();
  char b[400];
  if (ch < 1000) std::snprintf(b, sizeof b, "%s %d \"%s\"", kanal.c_str(), ch, radio.channelName(ch).c_str());
  else std::snprintf(b, sizeof b, "%s \"%s\"", kanal.c_str(), radio.channelName(ch).c_str());
  header_ = b;
  const Radio::Person* p = radio.person(station);
  about_ = p ? p->name : std::string();
  for (const Radio::Message* m : radio.messagesOf(ch)) {
    // FUN_004e5530: person +0xC == 0 ("Du") -> own name Player +0x3A0, else person +0x10
    std::string name = m->senderId == 0 ? ownName : m->sender;
    if (const Radio::Person* q = m->senderId > 0 ? radio.person(m->senderId) : nullptr) name = q->name;
    Entry e;
    e.senderId = m->senderId;
    e.text = name.empty() ? " " + m->text : " " + name + " : " + m->text;  // 0x5d32b4 " %s" / 0x5d32b8 " %s : %s"
    if (m->senderId == station) e.text[0] = '>';
    if (m->senderId == station) rows_.push_back(int(entries_.size()));
    entries_.push_back(std::move(e));
  }
}

std::string PlayerReport::rowText(int row) const {
  if (row < 0 || size_t(row) >= rows_.size()) return {};
  return entries_[size_t(rows_[size_t(row)])].text.substr(1);
}

bool PlayerReport::marked(int row) const {
  return row >= 0 && size_t(row) < rows_.size() && entries_[size_t(rows_[size_t(row)])].text[0] == '>';
}

void PlayerReport::toggle(int row) {
  if (row < 0 || size_t(row) >= rows_.size()) return;
  char& c = entries_[size_t(rows_[size_t(row)])].text[0];
  c = c == '>' ? ' ' : '>';
}

std::optional<PlayerReport::Out> PlayerReport::build(const std::string& subject) const {
  bool any = false;
  for (size_t r = 0; r < rows_.size(); ++r) any = any || marked(int(r));
  if (!any) return std::nullopt;
  Out o;
  o.station = station_;
  o.about = about_;
  o.subject = subject.substr(0, kMaxSubject);
  // FUN_004e5810 0x4e5861: the header line with its leading blanks skipped, when longer than one character
  const size_t lead = header_.find_first_not_of(' ');
  if (header_.size() > 1 && lead != std::string::npos && header_.size() - lead > 1) o.lines.push_back(header_.substr(lead));
  const int n = int(entries_.size());
  int next = -1;  // esi: first entry not yet sent
  for (size_t r = 0; r < rows_.size(); ++r) {
    if (!marked(int(r))) continue;
    const int idx = rows_[r];
    // 0x4e58e0: idx + 1 < 5 before any window -> 0, else max(esi, idx - 5). For index 4 before any window that is -1:
    // FUN_00425990(-1) walks no step and returns the first entry, so entry 0 is sent twice (as in the original)
    const int from = idx + 1 < kContext && next == -1 ? 0 : std::max(next, idx - kContext);
    const int to = n - idx - 1 < kContext ? n - 1 : idx + kContext;
    for (int i = from; i <= to; ++i) {
      const std::string& t = entries_[size_t(std::max(i, 0))].text;
      o.lines.push_back(t[0] == '>' ? t : t.substr(1));  // 0x4e5933: '>' as is, else text + 1
    }
    next = std::max(next, to + 1);
  }
  for (std::string& l : o.lines) l = l.substr(0, kMaxLine);
  if (o.lines.size() > kMaxLines) o.lines.resize(kMaxLines);
  return o;
}

}  // namespace sarac
