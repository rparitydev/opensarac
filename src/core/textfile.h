// Text/script files (FUN_004881d0): plain file, else "$" variant decrypted as B_FILE.
// Spec: docs/formats/text_files.md
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sarac {
class Vfs;

// Name with last extension char replaced by '$' (FUN_004923d0), e.g. "TEXTS.GXT" -> "TEXTS.GX$".
std::string dollarName(std::string_view name);

// Returns the lines (raw bytes, cp1252/Shift-JIS) of a text file.
std::optional<std::vector<std::string>> loadTextLines(const Vfs& vfs, std::string_view name);

}  // namespace sarac
