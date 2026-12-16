#include "server/reports.h"
#include "core/portable.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>

namespace sarac::server {

namespace {
void put(std::vector<char>& rec, size_t at, size_t len, const std::string& s) {  // strncpy + terminating 0
  std::memcpy(rec.data() + at, s.data(), std::min(s.size(), len - 1));
}
std::string get(const char* p, size_t len) { return std::string(p, strnlen(p, len)); }
}  // namespace

bool ReportStore::write(const std::string& reporter, const std::string& about, const std::string& subject,
                        const std::vector<std::string>& lines, int64_t timeSeconds, std::string* fileOut) {
  std::string body = "Report from player \"" + reporter + "\" about player \"" + about + "\"\n";
  body += "Subject : " + (subject.empty() ? std::string("None") : subject) + "\n";
  for (const std::string& l : lines) body += (!l.empty() && l[0] == '>' ? "" : " ") + l + "\n";
  return writeFile(reporter, about, subject, body + "\n", timeSeconds, fileOut);
}

bool ReportStore::writeRefinery(const std::string& owner, const std::string& refinery, const std::string& subject,
                                const std::vector<std::pair<int64_t, std::string>>& lines, int64_t timeSeconds,
                                std::string* fileOut) {
  const std::string who = owner.empty() ? "NoName" : owner;
  std::string body = "Report Refinety " + refinery + " from player \"" + who + "\"\n";
  body += "Subject : " + (subject.empty() ? std::string("None") : subject) + "\n";
  for (const auto& [t, text] : lines) {
    const std::time_t tt = std::time_t(t);
    const std::tm tm = utcTime(tt);
    char b[48];
    std::snprintf(b, sizeof b, "%i.%i.%i ", tm.tm_mon + 1, tm.tm_mday, tm.tm_year);
    body += b + text + "\n";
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
    char b[32];
    std::snprintf(b, sizeof b, "%i%c", int32_t(timeSeconds), c);
    const std::string s = b;
    name = s.size() > 9 ? s.substr(s.size() - 9) : s;
    file = dir_ / (name + ".rep");
    if (!std::filesystem::exists(file, ec) || c == 'z') break;
  }
  {
    std::ofstream f(file, std::ios::binary);
    if (!f) return false;
    f << body;
    if (!f) return false;
  }
  std::vector<char> rec(kRecord, 0);
  put(rec, 0x00, 0x20, reporter);
  put(rec, 0x20, 0x41, subject.empty() ? "None" : subject);
  put(rec, 0x61, 0x20, about);
  const int32_t t = int32_t(timeSeconds);
  for (int i = 0; i < 4; ++i) rec[0x84 + size_t(i)] = char((uint32_t(t) >> (8 * i)) & 0xFF);  // i386: little endian
  put(rec, 0x88, 0x14, name);
  std::ofstream idx(dir_ / "sarac.rep", std::ios::binary | std::ios::app);  // EndReport: fopen "ab", fwrite 0xA0
  idx.write(rec.data(), std::streamsize(rec.size()));
  if (!idx) return false;
  if (fileOut) *fileOut = file.string();
  return true;
}

std::vector<ReportStore::Header> ReportStore::headers() const {
  std::vector<Header> out;
  std::ifstream f(dir_ / "sarac.rep", std::ios::binary);
  std::vector<char> rec(kRecord);
  while (f.read(rec.data(), std::streamsize(kRecord))) {
    Header h;
    h.reporter = get(rec.data(), 0x20);
    h.subject = get(rec.data() + 0x20, 0x41);
    h.about = get(rec.data() + 0x61, 0x20);
    uint32_t t = 0;
    for (int i = 0; i < 4; ++i) t |= uint32_t(uint8_t(rec[0x84 + size_t(i)])) << (8 * i);
    h.time = int32_t(t);
    h.file = get(rec.data() + 0x88, 0x14);
    h.read = uint8_t(rec[0x9C]);
    out.push_back(std::move(h));
  }
  return out;
}

}  // namespace sarac::server
