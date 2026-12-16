// Language edition of the user's game data (docs/gameplay/01_game_flow.md "Editions").
//
// The original selects the language with its command line (Main_ParseCommandLine -> DAT_00639754: 0 English,
// 1 Japanese "/Japan", 2 German "/German") and derives the file names from it: the first letter of the extension is
// replaced ("TEXT\texts.txt" -> "texts.jxt" / "texts.gxt", FUN_004277c0; "TRN\SARAC00.KLP" -> ".JLP" / ".GLP",
// FUN_00544520), sub-dialogs try the language variant of a ".D.." name and fall back to it (FUN_00431040), and a few
// files carry a suffix letter instead ("cabin\sarac.cbn" / "saracj.cbn" / "saracg.cbn", FUN_00530f60).
// OpenSARAC has no installer that passes the switch: it detects the edition from the files that are present
// (detectEdition) and the user can override it (--lang, "Language =" in the user configuration).
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sarac {

class Vfs;

enum class Edition : int { English = 0, Japanese = 1, German = 2 };  // values = DAT_00639754

// "English" / "Japanese" / "German"
const char* editionName(Edition e);
// own text language of the edition ("en" / "de"); Japanese uses English (no Japanese own texts)
const char* editionTextLanguage(Edition e);
// "en", "english", "e", "de", "german", "g", "ja", "japanese", "j" (any case)
std::optional<Edition> parseEdition(std::string_view s);

// The edition's variant of a file name given in its English form: the first letter of the (last) extension becomes
// 'J' / 'G' (case kept); English names stay. "TEXT\\TEXTS.TXT" -> "TEXT\\TEXTS.GXT".
std::string editionFileName(std::string_view englishName, Edition e);
// The "cbn" style: suffix letter before the extension ("CABIN\\SARAC.CB$" -> "CABIN\\SARACG.CB$").
std::string editionSuffixName(std::string_view englishName, Edition e);

// The editions whose language files (TEXT\TEXTS.?XT, TRN\DEVICES.?XT, TRN\PLAYER.?XT, ...; plain or compiled) are
// present and not empty - at least 4 of the 7 -, in the order English, Japanese, German.
std::vector<Edition> editionsPresent(const Vfs& vfs);

struct EditionChoice {
  Edition edition = Edition::English;
  std::vector<Edition> present;  // what the data contains
  bool overridden = false;       // chosen by the user
  bool missing = false;          // the chosen / any edition has no text file
  std::string describe() const;  // e.g. "German edition (detected: TEXT\TEXTS.GXT)"
};
// Detection: the user's choice if given, else the only edition present, else English (the original's default without
// a language switch) when several are present. **assumption** A300: an installation contains one edition.
EditionChoice chooseEdition(const Vfs& vfs, std::optional<Edition> wanted);

}  // namespace sarac
