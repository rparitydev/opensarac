// F11 item descriptions (TRN\KLPHELP.GX$, FUN_00464ea0): word wrap of a ".IND" section to the width of the text box
// 765. Paragraphs (".ENDPAR") start with the indent "   " (DAT_005b6770); words are joined by one space; a line that
// is full is justified by widening the gaps in turn (vtable +8 FUN_004652d0) - the last line of a paragraph is not;
// a word wider than the box is cut by characters (FUN_00464e10).
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace sarac {

std::vector<std::string> wrapItemHelp(const std::vector<std::string>& raw,
                                      const std::function<int(const std::string&)>& width, int limit);

}  // namespace sarac
