#include "server/reports.h"
#include "core/portable.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>

namespace sarac::server {

namespace {
void put(std::vector<char>& rec, size_t at, size_t len, const std::string& text) {  // strncpy + terminating 0
  std::memcpy(rec.data() + at, text.data(), std::min(text.size(), len - 1));
}
std::string get(const char* field, size_t len) { return std::string(field, strnlen(field, len)); }
}  // namespace

bool ReportStore::write(const std::string& reporter, const std::string& about, const std::string& subject,
                        const std::vector<std::string>& lines, int64_t timeSeconds, std::string* fileOut) {
  std::string body = "Report from player \"" + reporter + "\" about player \"" + about + "\"\n";
  body += "Subject : " + (subject.empty() ? std::string("None") : subject) + "\n";
  for (const std::string& line : lines) body += (!line.empty() && line[0] == '>' ? "" : " ") + line + "\n";
  return writeFile(reporter, about, subject, body + "\n", timeSeconds, fileOut);
}

bool ReportStore::writeRefinery(const std::string& owner, const std::string& refinery, const std::string& subject,
                                const std::vector<std::pair<int64_t, std::string>>& lines, int64_t timeSeconds,
                                std::string* fileOut) {
  const std::string who = owner.empty() ? "NoName" : owner;
  std::string body = "Report Refinety " + refinery + " from player \"" + who + "\"\n";
  body += "Subject : " + (subject.empty() ? std::string("None") : subject) + "\n";
  for (const auto& [time, text] : lines) {
    const std::time_t tt = std::time_t(time);
    const std::tm tm = utcTime(tt);
    char date[48];
    std::snprintf(date, sizeof date, "%i.%i.%i ", tm.tm_mon + 1, tm.tm_mday, tm.tm_year);
    body += date + text + "\n";
  }
  return writeFile(who, refinery, subject, body + "\n", timeSeconds, fileOut);
}

bool ReportStore::writeFile(const std::string& reporter, const std::string& about, const std::string& subject,
                            const std::string& body, int64_t timeSeconds, std::string* fileOut) {
  std::error_code ec;
  std::filesystem::create_directories(dir_, ec);
  // the original server: sprintf("%i%c", time, letter), the last 9 characters, "SARAC/" + name + ".rep" until it is free
  std::string name;
  std::filesystem::path file;
  for (char c = 'a';; ++c) {
    char digits[32];
    std::snprintf(digits, sizeof digits, "%i%c", int32_t(timeSeconds), c);
    const std::string number = digits;
    name = number.size() > 9 ? number.substr(number.size() - 9) : number;
    file = dir_ / (name + ".rep");
    if (!std::filesystem::exists(file, ec) || c == 'z') break;
  }
  {
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    out << body;
    if (!out) return false;
  }
  std::vector<char> rec(kRecord, 0);
  put(rec, 0x00, 0x20, reporter);
  put(rec, 0x20, 0x41, subject.empty() ? "None" : subject);
  put(rec, 0x61, 0x20, about);
  const int32_t time32 = int32_t(timeSeconds);
  for (int i = 0; i < 4; ++i)
    rec[0x84 + size_t(i)] = char((uint32_t(time32) >> (8 * i)) & 0xFF);  // i386: little endian
  put(rec, 0x88, 0x14, name);
  std::ofstream idx(dir_ / "sarac.rep", std::ios::binary | std::ios::app);  // EndReport: fopen "ab", fwrite 0xA0
  idx.write(rec.data(), std::streamsize(rec.size()));
  if (!idx) return false;
  if (fileOut) *fileOut = file.string();
  return true;
}

std::vector<ReportStore::Header> ReportStore::headers() const {
  std::vector<Header> out;
  std::ifstream in(dir_ / "sarac.rep", std::ios::binary);
  std::vector<char> rec(kRecord);
  while (in.read(rec.data(), std::streamsize(kRecord))) {
    Header header;
    header.reporter = get(rec.data(), 0x20);
    header.subject = get(rec.data() + 0x20, 0x41);
    header.about = get(rec.data() + 0x61, 0x20);
    uint32_t time32 = 0;
    for (int i = 0; i < 4; ++i) time32 |= uint32_t(uint8_t(rec[0x84 + size_t(i)])) << (8 * i);
    header.time = int32_t(time32);
    header.file = get(rec.data() + 0x88, 0x14);
    header.read = uint8_t(rec[0x9C]);
    out.push_back(std::move(header));
  }
  return out;
}

}  // namespace sarac::server
