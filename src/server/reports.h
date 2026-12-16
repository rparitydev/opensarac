#pragma once
// Player reports: one text file per report "SARAC/<last 9 of "%i%c" time, letter>.rep" (letter 'a'.. until the name
// is free) and the index "SARAC/sarac.rep" with fixed-size records (appended).
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sarac::server {

class ReportStore {
 public:
  explicit ReportStore(std::filesystem::path dir) : dir_(std::move(dir)) {}
  // index record (the original server): reporter (0x20), subject (0x41, "None" when empty), about
  // (0x20), time (i32), file name (0x14), read flag 0
  struct Header { std::string reporter, subject, about, file; int32_t time = 0; uint8_t read = 0; };
  static constexpr size_t kRecord = 0xA0;
  // the original server: "Report from player \"%s\" about player \"%s\"\n", "Subject : %s\n" ("None"), the lines ('>'
  // lines "%s\n", others " %s\n"), an empty line; false when the file cannot be written (event log 0x41 / 0x72)
  bool write(const std::string& reporter, const std::string& about, const std::string& subject,
             const std::vector<std::string>& lines, int64_t timeSeconds, std::string* fileOut = nullptr);
  // the original server: reporter = the owner ("NoName"), about = the refinery's name ("Refinery %i"),
  // "Report Refinety %s from player \"%s\"\n" (sic), "Subject : %s\n", per line "%i.%i.%i %s\n" (gmtime: month,
  // day, year - 1900, the original's order), an empty line
  bool writeRefinery(const std::string& owner, const std::string& refinery, const std::string& subject,
                     const std::vector<std::pair<int64_t, std::string>>& lines, int64_t timeSeconds,
                     std::string* fileOut = nullptr);
  std::vector<Header> headers() const;
  const std::filesystem::path& dir() const { return dir_; }

 private:
  bool writeFile(const std::string& reporter, const std::string& about, const std::string& subject,
                 const std::string& body, int64_t timeSeconds, std::string* fileOut);
  std::filesystem::path dir_;
};

}  // namespace sarac::server
