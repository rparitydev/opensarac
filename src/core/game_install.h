// The user's own installation of the original game: where it is and whether it is usable.
//
// OpenSARAC ships no original files; client, server and self test read the game data of an installed copy. The game
// directory is searched in this order (locate):
//   1. the command line (--data <dir>; the server also: GameDir in its config)
//   2. the environment variable OPENSARAC_DATA
//   3. the user config file (userConfigFile(): "GameDir <dir>")
//   4. the developer fallbacks: assets/GameFiles/Sarac below the working directory or the program's parent directory,
//      and the working directory itself
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace sarac::install {

// the per-user config directory: macOS ~/Library/Application Support/OpenSARAC, Windows %APPDATA%\OpenSARAC,
// otherwise $XDG_CONFIG_HOME/opensarac or ~/.config/opensarac
std::filesystem::path userConfigDir();
std::filesystem::path userConfigFile();  // userConfigDir() / "opensarac.cfg"

// "Key = value" (or "Key value") of a config file (';' comments, keys case-insensitive, quotes removed)
std::optional<std::string> valueFromConfig(const std::filesystem::path& cfgFile, const std::string& key);
// Sets "key = value" in a config file, which is created if needed; everything else in it stays as it is. Values that
// need it are quoted. false + err: not writable, or the value cannot be stored.
bool setConfigValue(const std::filesystem::path& cfgFile, const std::string& key, const std::string& value,
                    std::string* err = nullptr);

// The server and the agent name of online play: the command line first, else "Server =" / "Name =" of the config file.
// What the command line names is stored there for the next start. offline: no server, the file is left alone.
struct Online {
  std::string server, name;  // empty server: single player
  bool serverFromConfig = false;
};
Online chooseOnline(const std::string& cliServer, const std::string& cliName, bool offline,
                    const std::filesystem::path& cfgFile, std::string* err = nullptr);
// "GameDir = <dir>"
std::optional<std::filesystem::path> gameDirFromConfig(const std::filesystem::path& cfgFile);

struct Located {
  std::filesystem::path dir;  // empty: nothing found
  std::string source;         // "command line", "OPENSARAC_DATA", the config file's path, "default"
};
// cliDir: the --data argument (empty: none). An explicit choice (1.-3.) is returned even when it is not usable, so
// that check() can name what is wrong with it; the fallbacks (4.) only when they hold the game.
Located locate(const std::string& cliDir, const char* argv0);

struct Check {
  bool ok = false;                   // all required files present
  std::vector<std::string> missing;  // required files not found
  std::vector<std::string> notes;    // optional files not found, unknown version
  std::string version;               // the known release, or empty
};
Check check(const std::filesystem::path& dir);

// a known release, by the CRC-32 and size of its SARAC.EXE
struct Release {
  uint32_t exeCrc;
  uint32_t exeSize;
  const char* name;
};
const std::vector<Release>& knownReleases();
uint32_t crc32(const void* data, size_t n, uint32_t crc = 0);

// a text for the user: what went wrong and the three ways to point OpenSARAC at the game
std::string howTo(const Located& where, const Check& c);

}  // namespace sarac::install
